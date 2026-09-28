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

	// The 1999 client's controller cadence (ms/tile), what an unmigrated world.db ramps at; NOT the column's
	// default (40, user's number 2026-09-06 - spells.md 4.45), so an old database keeps its old pacing.
	inline constexpr int spell_beat_step_fallback_ms = 80;
	// The wire ceiling (spell_beat::offset_ms is a u16); an authored beat_step_ms above this is clamped at load.
	inline constexpr int max_beat_offset_ms = std::numeric_limits<std::uint16_t>::max();

	// What an outcome DRAWS, separate from what it DOES (world.db spell_outcomes.emits_beats; spells.md 4.42):
	// none/per_tile/single_at_aim/direct_only. Closed set - an unknown value repairs to per_tile at load.
	inline constexpr int beat_mode_none = 0;
	inline constexpr int beat_mode_per_tile = 1;
	inline constexpr int beat_mode_single_at_aim = 2;
	inline constexpr int beat_mode_direct_only = 3;

	[[nodiscard]] inline constexpr bool is_known_beat_mode(int mode)
	{
		return mode == beat_mode_none || mode == beat_mode_per_tile || mode == beat_mode_single_at_aim ||
		       mode == beat_mode_direct_only;
	}

	// Whether an outcome in this mode draws a beat on this tile of its footprint, asked once per tile during
	// the resolver's sweep. Pure, so a self-test can drive it without a session/map/cast. `false` for
	// none/single_at_aim is not a refusal - both skip the sweep's beat block entirely (single_at_aim already
	// dropped its one beat above the sweep). `direct` must come from the collector, never re-derived from
	// coordinates - a corridor's flattened footprint cannot separate a spine tile from a splashed one.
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
	// Most sub-strikes one outcome may author. Derived from hb::shared::net::max_spell_beats (each strike is
	// one beat, 4.48) since an applications count grows as count x (2 x radius + 1)^2; spell_service.cpp
	// static_asserts the two numbers agree.
	inline constexpr int max_strike_count = 256;

	// Multi-strike: `scatter_radius` (half-extent) is where strike_count strikes land, rolled once per cast;
	// the outcome's whole damaged area is the box max(scatter_radius, radius), each strike's splash clipped
	// into it (spells.md, PM 2026-09-07 - the max, not scatter alone, is what lets a concentrated volley
	// still spread damage). Moves no tile on any row seeded so far.

	// Persistent ground fields (world.db migration 0093; plans/ground_fields.md 7): the shape an
	// outcome_kind::place_field row lays. NOT Magic.cfg's Value11 and must not be named off it - this column
	// inverts it (1 = RECT, 2 = WALL vs. Value11's 1 = wall, 2 = field; ground_fields.md 7's claim otherwise
	// is wrong, corrected in world.db 0093's header).
	inline constexpr int field_shape_none = 0;  // not a field - every row that predates migration 0093
	inline constexpr int field_shape_rect = 1;  // field_width x field_height, centred on the aim
	inline constexpr int field_shape_wall = 2;  // field_width cells laid ACROSS the cast direction

	[[nodiscard]] inline constexpr bool is_known_field_shape(int shape)
	{
		return shape == field_shape_none || shape == field_shape_rect || shape == field_shape_wall;
	}

	// A bound on the WIRE, not a game rule (ground_fields.md 9): every cell is its own ground_field_appeared
	// message. Enforced at placement, not by clamping width/height at load - the loader still warns when
	// width x height exceeds this.
	inline constexpr int max_field_cells = 64;

	// One named expression rather than `std::max` open-coded wherever a footprint is needed.
	[[nodiscard]] inline constexpr int strike_box_radius(int scatter_radius, int splash_radius)
	{
		return std::max(scatter_radius, splash_radius);
	}

	// The corridor's per-step splash (spell_outcomes.radius on a line_caster_to_target row, user 2026-09-07):
	// each Bresenham step's tile carries a square of half-extent `radius`, unioned with (not doubled onto)
	// the 1999 plus from spells.line_width_tiles - the resolver emits the square then only the arms beyond it.
	inline constexpr int line_splash_none = 0;
	// Derived, not chosen: a corridor's cost grows as steps x (2*radius+1)^2, and 15x15=225 fits
	// hb::shared::net::max_spell_beats while 17x17=289 does not (static_assert'd in the .cpp).
	inline constexpr int max_line_splash_radius = 7;

	// Direct versus splash damage (world.db spell_outcomes.splash_damage_pct, user 2026-09-07): within one
	// damage outcome the impact tile pays its roll in full, every other covered tile pays splash_damage_pct
	// percent of that same roll. The impact tile is a property of the outcome's shape (each strike's own tile
	// for multi-strike, the Bresenham path for a corridor, the anchor otherwise) and is keyed on the outcome's
	// target, never on a spell name, so an unauthored spell inherits the right reading automatically.
	inline constexpr int splash_damage_pct_none = 0;
	inline constexpr int splash_damage_pct_full = 100;
	// The pre-migration fallback, deliberately NOT the column's default (50): 100 is the arithmetic identity,
	// so an unmigrated world.db keeps behaving as it did rather than silently halving every area spell.
	inline constexpr int splash_damage_pct_fallback = splash_damage_pct_full;
	// The floor a non-zero splash rounds up to, so a small roll at a low percentage cannot read as "no splash".
	// Applies only when both the roll and the percentage are already above zero.
	inline constexpr int splash_damage_floor = 1;

	// What one application pays. Pure and constexpr so the self-test drives it directly. Applied to the roll,
	// never to the band (one roll per application, then scaled - a separate draw would narrow the variance).
	// Rounded half away from zero, then floored (unlike the occupancy graze, which has no floor). 100 returns
	// the roll untouched.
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

	// Whether this application took the outcome's whole payload (true on an impact tile always, on a splashed
	// tile only with no falloff). Exists for grants_experience: follows the PAYLOAD, not the geometry, so an
	// area-only outcome like Chill Wind still pays on every tile (migration 0084 collapsed direct/splash row
	// pairs into one row each; sql agent, 2026-09-07). A strict no-op at splash_damage_pct 100.
	[[nodiscard]] inline constexpr bool takes_full_payload(int splash_damage_pct, bool direct)
	{
		return direct || splash_damage_pct >= splash_damage_pct_full;
	}

	// One entry of a spell's outcome set (world.db spell_outcomes): what actually happens, to whom, for how
	// much. Named, typed fields rather than value1..valueN, unlike the 1999 file's overloaded m_sValue4.
	struct spell_outcome_def
	{
		int id = 0;
		int ordinal = 0;         // apply order, low to high - load-bearing: damage lands before a freeze
		int kind = 0;            // hb::shared::game::outcome_kind
		int target = 0;          // hb::shared::game::outcome_target
		int pool = 0;            // hb::shared::game::stat_pool; read by restore_pool/drain_pool only (spells.md 4.38)
		int radius = 0;          // tiles, half-extent for area targets (0 = single tile); also the per-strike
		                         // splash on multi-strike and the per-step splash on a corridor (spells.md 4.48).
		                         // Purely the footprint SIZE - splash_damage_pct below says how hard it hits.
		int chance_pct = 100;    // rolled per target (the original's per-target resistance roll)
		int roll_group = 0;      // 0 = always applies; non-zero is one weighted pick-one, resolved once per cast
		int roll_weight = 1;     // relative weight inside roll_group; 0 = never picked
		int magnitude_min = 0;   // magnitude as a plain range (code owns the curve); bonus is a guaranteed
		int magnitude_max = 0;   // floor separate from the scaled roll
		int magnitude_bonus = 0;
		int scale_stat = 0;      // hb::shared::game::stat_code (MAG is the potency stat, never INT)
		int scale_floor = 0;     // points at or below this contribute nothing
		double scale_percent_per = 0.0; // + this % of the roll per point above the floor
		int duration_ms = 0;     // how long THIS entry's status lasts
		int tick_ms = 0;         // makes it periodic
		int item_id = 0;         // 0 = none (NULL in the table)
		int status_effect_id = 0;
		int creature_id = 0;
		int quantity = 1;
		bool grants_experience = false; // 1999 paid experience for the AIMED roll only, never for splash
		// One of beat_mode_*, read from `emits_beats`. Named for the mode, not the column, so a stale
		// `if (outcome.emits_beats)` boolean read fails to compile instead of silently misreading a new mode.
		// Presentation only in every mode - must never gate application.
		int beat_mode = beat_mode_per_tile;
		// Multi-strike (world.db migration 0072; spells.md 4.48): strike_count strikes scatter inside the
		// scatter_radius square, each splashing `radius`, clipped to strike_box_radius(). Read together via
		// is_multi_strike(), never apart.
		int strike_count = strike_count_single;   // >= 1 (schema CHECK), clamped to max_strike_count at load
		int scatter_radius = scatter_radius_none; // >= 0 (schema CHECK), tiles, a half-extent
		// ms added per strike, in roll order (world.db migration 0073, superseding a derived stagger that read
		// as simultaneous within a tight scatter - user, 2026-09-07). Added to the distance ramp, not
		// substituted for it. 0 reproduces the old derived behaviour.
		int strike_step_ms = strike_step_none_ms; // >= 0 (schema CHECK), clamped to max_beat_offset_ms at load
		// What a non-impact tile pays as a percentage of the impact tile's roll (world.db migration 0084, user
		// 2026-09-07); 100 = identity, 0 = impact only. Read by the `damage` kind only - a heal or restore does
		// not fall off. Composes with the occupancy graze (spells.md 4.4b), not competing with it.
		int splash_damage_pct = splash_damage_pct_fallback; // 0..100 (schema CHECK), clamped again at load
		// Persistent ground fields (world.db migration 0093; ground_fields.md 7): read by outcome_kind::place_field
		// only; all five default to "not a field", the state every pre-0093 row carries.
		int field_shape = field_shape_none; // field_shape_rect / field_shape_wall; 0 = not a field
		// Full tile counts, not half-extents - the only place in this schema where that's true (spells.md 4.49
		// on why the strike spells were refused this). On a wall, field_width is cells across the cast
		// direction and field_height is unread; an even width puts the extra cell on the positive side.
		int field_width = 0;
		int field_height = 0;
		// "One per tile" bucket this field occupies, keyed by effect group not spell id so a Fire Wall over a
		// Fire Field draws one flame (ground_fields.md 6a; key is map, tile, field_group). 0 is a real group,
		// not "ungrouped" - two default fields replace each other rather than stacking.
		int field_group = 0;
		// Outcome set applied at each cell on each tick, as if that cell were the aim. 0 = none, refused by the
		// boot validator on a place_field row. A reference, not new vocabulary - Fire Wall is one `damage` row,
		// Poison Cloud adds `apply_status` -> poison; nothing about a field needed its own outcome kind.
		int field_outcome_set_id = 0;
	};

	// Is this outcome multi-strike - the one predicate written once so the question is never asked two ways.
	// Either field alone is enough: scatter_radius above 0 with count 1 is a legitimate "one strike somewhere
	// random" (Lightning Strike's volley turned down to one); count above 1 with scatter 0 means N strikes
	// stacked on the anchor tile.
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
		// hb::shared::game::damage_element, carried on every spell_hit and field this spell places. Derived at
		// load from aspects on a world.db at 0112+ (display_element_of below); `spells.element` is consulted
		// only when the damage model is not seeded, since the forest isn't read there.
		int element = 0;
		int category = 0;           // hb::shared::game::spell_category

		int required_int = 0;       // INT gates LEARNING; this is the cast-time backstop
		int required_level = 0;
		// First requirement that is neither INT nor level (world.db 0096; plans/spells.md 4.50 item 8). 0 = no
		// requirement (every row shipped so far). Not yet on the spell cache row - a KNOWN gap, since a spell
		// gated on spirit alone would still display as castable; adding it is a wire change for the client agent.
		int required_spirit = 0;
		int mana_cost = 0;
		int circle = 0;
		bool learnable = true;
		bool buyable = false;
		int learn_cost = 0;

		int cast_ms = 0;            // wind-up; the caster is rooted for it
		int cooldown_ms = 0;
		// `spells.duration_ms` is retired and deliberately not loaded (world.db 0093's header; ground_fields.md
		// 7): a field's lifetime belongs on the placement outcome, spell_outcomes.duration_ms, not here. The
		// column still exists (SQLite can't drop it without a table rebuild) but reads 0 on every row; do not
		// re-add the read.
		// Beat ramp, per spell: ms of schedule per tile of distance from the caster, so a tile `reach` away is
		// due at reach * this (world.db 0066; plans/spells.md 4.45). The damage deadline is computed from it;
		// the client's `speed_tiles` stays display-only except for a local cast with no beat. 0 = no ramp,
		// reproducing pre-beat instant resolution.
		int beat_step_ms = spell_beat_step_fallback_ms;

		int cast_range_tiles = 0;
		int area_x_tiles = 0;       // the CLIENT's ground-preview half-extents. NEVER read to resolve.
		int area_y_tiles = 0;
		int line_start_tiles = 0;   // first line step resolved
		int line_length_tiles = 0;  // last line step resolved
		// Half-width around each step, as the 1999 four-arm plus (1 = the plus the original walks). Not the
		// only column that widens a corridor - spell_outcomes.radius adds a per-step square, unioned with this
		// one, so a row whose radius already covers this contributes nothing extra.
		int line_width_tiles = 0;

		int tick_count = 1;         // 1 reproduces 1999 exactly (one instant resolution)
		int tick_interval_ms = 0;
		int hits_per_tick = 1;
		// Budgets of HITS (damage applications only - a status/removal/heal/restore/item grant spends nothing
		// from either), so a rider sorting after a full cap can still land (user, 2026-09-07).
		int max_hits_per_target_per_tick = 0; // 0 = uncapped
		int max_hits_per_target_total = 0;    // 0 = uncapped
		// Most times ONE STRIKE (one beat, one sprite - 4.48) may hit ONE target; counter restarts each strike.
		// Composes with the two caps above rather than replacing them (world.db migration 0073; user's rule:
		// hits are per spawned projectile per target).
		int max_hits_per_target_per_strike = hits_per_strike_uncapped; // 0 = uncapped
		bool retarget_each_tick = true;       // resolve the target set FRESH at each tick

		bool can_target_self = false;
		bool can_target_friendly = false;
		bool can_target_enemy = true;
		bool requires_wand = true;
		// Authored answer to "is this spell allowed in a no-damage zone", independent of its outcome set
		// (world.db 0081; see plans/spells.md 4.57/4.57a). Defaults false: an unmigrated world.db or an
		// unset flag both refuse rather than silently admit a damaging spell.
		bool castable_in_no_damage_zone = false;

		std::vector<spell_outcome_def> outcomes; // sorted by ordinal, then by id

		// What a hit of this spell carries: the declared aspect plus its ancestors via aspects.parent_id,
		// computed once at load so the damage path never walks a parent (world.db 0112; see plans/spells.md
		// 4.73b). Defaults to the magic element, which is also what every spell carries on a pre-0112 world.db.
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
	// The parent is the only column with any mechanism behind it - 0111 stores a DECLARED aspect, not a
	// closure, so duplicating the parent relation into every spell row cannot drift from it (world.db 0108).
	struct aspect_node
	{
		std::string internal_name; // lowercase; the client labels the CODE through lang.json, never this
		int parent_id = 0; // 0 = a root (nullable column; NULL also reads as damage_type::none)
	};

	// world.db schema carrying status_effects.persists_through_death (plans/spells.md 4.79); below it every
	// status reads as not persisting, which is the ruling's own default.
	inline constexpr int persists_through_death_world_schema = 116;

	// One entry of the status catalog (world.db status_effects). A row that only combines the GATE columns
	// is DATA needing no code - blocks_move + blocks_cast IS Paralyze, tick + damage_floor_hp IS Poison.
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
		// Ends the moment the carrier takes a harmful blow, read on apply_health_delta (world.db 0096; plans/
		// spells.md 4.50 item 15). The one column separating Hold Person (30s, breakable) from Paralyze (15s,
		// absolute); defaults false, matching an unmigrated world.db.
		bool breaks_on_damage = false;
		// Ends when the carrier begins an incantation: read at handle_spell_arm's wind-up, past all aimless
		// gates and just before the spell_cast_begin broadcast (world.db 0104, Invisibility; user, 2026-09-08
		// moved this from the cast spend to the wind-up - see dev-changelog.md / rationale_log for app.cpp's
		// self-test). Deliberately a separate column from breaks_on_attack so a future status can want one
		// without the other. Defaults false.
		bool breaks_on_cast = false;
		// Ends when the carrier commits an attack: read where handle_attack stamps last_attack_seconds, past
		// validation, so a refused swing breaks nothing but a peace-stance or no-damage-zone swing does - the
		// deliberate opposite of breaks_on_damage, which reads a zero delta as nothing happening.
		bool breaks_on_attack = false;
		// Survives its carrier's death, the one exception to "death clears every status" (world.db 0116; plans/
		// spells.md 4.79). No row sets it today. Read once, in world_runtime::status_survives_death; a survivor
		// stays in the death broadcast's set and is what a revive stands up with, but never survives a logout.
		//
		// Defaults false, matching a world.db below 0116 - the ruling itself, every status clears at death.
		bool persists_through_death = false;
		// Gates on systems that predate these spells: chat delivery, the entity streamer, the move validator
		// (world.db 0101; plans/spells.md 4.50 items 20/22/27). False/0 is the safe default throughout. The
		// fourth column this migration added, cast_success_modifier_pct, is no longer loaded - see plans/
		// spells.md around 3048-3183 for why Confusion moved onto disguises_factions and left it unread.
		// Scrambles chat, read per recipient at delivery so it fires whichever end carries it (Confuse
		// Language #42; plans/spells.md 4.50 item 22).
		bool jumbles_chat = false;
		// Hides the carrier from enemies, read by the entity streamer so an enemy is never sent the entity at
		// all (Invisibility #32; plans/spells.md 4.50 item 20). Allies and neutrals still see it.
		bool hides_from_enemies = false;
		// Reverses the carrier's movement controls (Illusion Movement #77/#95; plans/spells.md item 27). The
		// server cannot enforce this - a move_request already carries the chosen tile - so this is a client
		// input-transform flag, loaded and exposed but read by nothing here.
		bool inverts_movement = false;
		// Speed factor (world.db 0078): 1.0 normal, 0.5 half speed. Replaced speed_scale_pct, an action-time
		// percentage, so both unit and direction inverted (plans/spells.md 2343-2355); world_runtime's
		// status_gates converts it back to an action-time multiplier for the cadences.
		double speed_modifier_factor = hb::shared::game::speed_modifier_factor_normal;
		int damage_floor_hp = 0;    // 1 = its own ticks never kill (poison's rule)
		// The first two columns that move a computed value rather than gating an action (plans/spells.md 4.39).
		// defense_bonus SUMS across live statuses; protections below compose by multiplying what each lets
		// through - see world_runtime's status_protection_scale() for why addition was rejected.
		int defense_bonus = 0;      // flat, same unit as items.defense; SUMS across live statuses
		std::string display_id;     // the AURA art key; VISUAL ONLY, never validated here (like spells.display_id)

		// What this status does to a damage pass, keyed by the aspect it acts on (world.db 0078's
		// status_effect_damage_modifiers; replaces four columns with one enum + row). Sparse by contract: an
		// absent entry and a default-valued entry mean the same thing, and the whole catalogue holds one entry
		// today (magic_protection, on magic). A vector, not a map, since the damage path reads zero or one.
		struct damage_modifier
		{
			hb::shared::game::damage_type aspect = hb::shared::game::damage_type::none;
			// percent of a matching pass STOPPED: 0 takes it in full (the default), 100 is total immunity.
			int protection_pct = hb::shared::game::magic_protection_pct_none;
			// The one that points the other way: scales a pass the carrier DEALS, not one it takes. 1.0
			// normal. Read by world_runtime's status_damage_output_scale (Berserk; plans/spells.md 4.50 item
			// 18); no row seeds a non-1.0 value today.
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
		// By internal NAME - a linear scan (catalog is small, called at boot only). Exists so a self-test can
		// read the shipped row rather than restating its number as a literal (world.db 0099 moved Berserk's
		// factor and a literal copy would have gone stale silently).
		[[nodiscard]] const status_effect_definition* status_of_name(std::string_view internal_name) const;
		// One outcome set by id, in (ordinal, id) order; nullptr when empty. Exists for persistent ground
		// fields only (ground_fields.md 7): a place_field row names field_outcome_set_id and applies the whole
		// set at each cell each tick. A live field snapshots the returned vector at placement, same reason
		// pending_cast copies its spell - a content edit must not retarget an already-placed hazard.
		[[nodiscard]] const std::vector<spell_outcome_def>* outcome_set(int set_id) const;

		[[nodiscard]] std::size_t definition_count() const { return m_spells.size(); }
		[[nodiscard]] std::size_t status_count() const { return m_statuses.size(); }
		[[nodiscard]] std::size_t aspect_count() const { return m_aspects.size(); } // nodes in the damage-type forest
		// Did the loader find the 4.73b model seeded (does `aspects` hold the hidden `elemental` group)? False
		// on any world.db below 0112 - every spell then falls back to magic_pass_aspects().
		[[nodiscard]] bool damage_model_seeded() const { return m_damage_model_seeded; }
		// Every spell, read-only, for the damage-model self-tests: "Magic Protection reduces every damaging
		// spell" is a claim over all of them, and a hand-picked sample cannot make it.
		[[nodiscard]] const std::unordered_map<int, spell_definition>& definitions() const { return m_spells; }

		// Closure of a declared aspect set through the forest: { declared } U { every ancestor } (world.db
		// 0112; plans/spells.md 4.73b - no `magic` floor any more, an empty declared set returns empty). Pure
		// and static so self_test_aspect_closure can drive it with a synthetic forest; depth-bounded at
		// hb::shared::game::max_aspect_parent_depth since SQLite cannot express "no cycles" on parent_id. A
		// dangling parent stops the walk rather than failing it. Also used by cache_service, so the catalog and
		// the client cache can never disagree on a spell's displayed element.
		[[nodiscard]] static hb::shared::game::aspect_set aspect_closure(
			const std::unordered_map<int, aspect_node>& forest, const std::vector<int>& declared);

		// Boot validator for one outcome row: does its kind carry the reference and numbers it needs? Returns
		// the fault reason, or empty when sound; load() drops a faulted row and logs why. Pure and public so
		// self_test_outcome_validator can drive the whole table without a database.
		[[nodiscard]] static std::string_view outcome_fault(const spell_outcome_def& outcome);

		// Would an outcome_kind::none row still draw? An unconditionally-illegal `none` made Celebrating
		// Light's firework unshippable (plans/spells.md 4.50 item 4) - the client's whole visual and one-shot
		// sound live inside the per-outcome beat loop, so a purely cosmetic spell needs a `none` outcome that
		// emits a beat. Do not re-tighten this to unconditional; the row it would delete is a firework.
		[[nodiscard]] static bool cosmetic_outcome_draws(int beat_mode) { return beat_mode != beat_mode_none; }

#ifdef DEF_CLAUDE_TESTING
		// The validator's table, driven with synthetic rows and no database, so an authoring mistake becomes a
		// boot warning rather than a silent no-op at cast time. Pins the conditional `none` rule above by name
		// since it is the one rule that answers differently for two rows of the same kind.
		[[nodiscard]] static bool self_test_outcome_validator();

		// The closure walk and the model's pure rules, driven with synthetic forests and no database:
		//   - an element closes over `elemental` exactly once and carries no undeclared `magic` (double-dip
		//     guard, and 4.73b's retired cast floor staying retired).
		//   - `melee` closes to melee_pass_aspects() and `magic` to magic_pass_aspects(), matching the
		//     constants the melee sites and status tick use.
		//   - the display projection names the right code, Magic -> 0 included.
		//   - an 0111 forest is detected as unseeded, and the fallback set is caught on either keying.
		//   - a hostile parent chain terminates. A cycle in `aspects.parent_id` is a boot that never
		//     returns, and no seeded row can produce one, so nothing but this can tell whether the bound is there.
		[[nodiscard]] static bool self_test_aspect_closure();

		// The shipped rows, read from the catalog rather than restated - same shape, and same reason, as
		// self_test_damage_output_composition's Berserk half: a fixture that copies authored data is a second
		// copy with nothing keeping it in step. Asks the forest by name, asserts the
		// thirteen spells 4.73 reclassified to Magic, and asserts no spell carries physical/melee/arrow; on a
		// world.db below 0112 it asserts the fallback instead and logs that the seeded half was skipped.
		[[nodiscard]] static bool self_test_seeded_aspect_sets(const spell_service& spells);
#endif

	private:
		// Second half of the field gate: is one row legal INSIDE a field's payload set - no caster, no named
		// target, periodic rather than one-shot? Returns the fault reason, or empty when legal.
		[[nodiscard]] static std::string_view field_payload_fault(const spell_outcome_def& outcome);

		std::unordered_map<int, spell_definition> m_spells;             // by spells.id
		std::unordered_map<std::string, int> m_by_name;                 // spell_name -> spells.id
		std::unordered_map<int, status_effect_definition> m_statuses;   // by status_effects.id
		// Damage-type forest (world.db `aspects`), by code. Kept past load only for the boot line and the
		// self-test to read back; nothing on the damage path touches it, since every spell's closure was
		// already folded into spell_definition::aspects before load() returned.
		std::unordered_map<int, aspect_node> m_aspects;                 // by aspects.id (= damage_type)
		// The gate the loader took: true when `aspects` holds the hidden `elemental` group. False means every
		// spell carries magic_pass_aspects() and the boot logged that as an error.
		bool m_damage_model_seeded = false;
		// Every outcome set, kept past load so a set that no spell owns - a field's payload set - stays
		// reachable; a spell instead copies the set it names into its own `outcomes`.
		std::unordered_map<int, std::vector<spell_outcome_def>> m_outcome_sets; // by spell_outcome_sets.id
	};

} // namespace hb::server
