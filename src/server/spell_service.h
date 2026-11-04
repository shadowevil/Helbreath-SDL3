#pragma once

#include "service_util.h"

#include "shared/db/database.h"
#include "shared/game/damage.h"
#include "shared/game/spell.h"
#include "shared/util/claude_testing.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// The wire ceiling (spell_beat::offset_ms is a u16); an authored beat_step_ms above this is clamped at load.
	inline constexpr int max_beat_offset_ms = std::numeric_limits<std::uint16_t>::max();

	// The word /learnspell takes for every spell (HB-0732); a spell of that name is reached by id only.
	inline constexpr std::string_view spell_ref_all = "all";

	// What an outcome DRAWS, apart from what it does (spell_outcomes.emits_beats; spells.md 4.42). The values
	// are hb_world's, never renumbered; an unknown one repairs to per_tile at load.
	enum class beat_draw_mode : std::uint8_t
	{
		none = 0,
		per_tile = 1,
		single_at_aim = 2,
		direct_only = 3,
	};

	// Asked of the stored int before it is converted to beat_draw_mode at load.
	[[nodiscard]] inline constexpr bool is_known_beat_mode(int mode)
	{
		return mode == static_cast<int>(beat_draw_mode::none) ||
		       mode == static_cast<int>(beat_draw_mode::per_tile) ||
		       mode == static_cast<int>(beat_draw_mode::single_at_aim) ||
		       mode == static_cast<int>(beat_draw_mode::direct_only);
	}

	// Does this mode draw a beat on this footprint tile? Pure; `direct` comes from the collector, never from
	// coordinates. none and single_at_aim skip the sweep's beat block entirely.
	[[nodiscard]] inline constexpr bool beat_mode_draws_tile(beat_draw_mode mode, bool direct)
	{
		return mode == beat_draw_mode::per_tile || (mode == beat_draw_mode::direct_only && direct);
	}

	// --- multi-strike (spell_outcomes.strike_count / scatter_radius; spells.md 4.48) ---

	// The defaults that mean "not multi-strike": every row written before the columns is unchanged by
	// construction, and the resolver never enters the multi-strike path for it.
	inline constexpr int strike_count_single = 1;
	inline constexpr int scatter_radius_none = 0;
	// THE PER-STRIKE STAGGER (hb_world spell_outcomes.strike_step_ms). 0 = every strike is due at its own
	// tile's distance ramp and nothing else, which is exactly the volley 4.48 shipped with.
	inline constexpr int strike_step_none_ms = 0;
	// THE PER-STRIKE HIT CAP (hb_world spell_outcomes.max_hits_per_target_per_strike). 0 = uncapped, the same
	// convention spells.max_hits_per_target_per_tick / _total already use.
	inline constexpr int hits_per_strike_uncapped = 0;
	// Most sub-strikes one outcome may author, derived from max_spell_beats (one beat per strike, 4.48);
	// spell_service.cpp static_asserts the two agree.
	inline constexpr int max_strike_count = 256;

	// Multi-strike: strike_count strikes land within `scatter_radius`, rolled once per cast; the damaged area is
	// the box max(scatter_radius, radius) (PM 2026-09-07), each splash clipped into it.

	// Persistent ground fields (legacy world 0093; ground_fields.md 7): the shape a place_field row lays. It
	// INVERTS Magic.cfg's Value11 (1 = rect, 2 = wall), so never name it off that.
	enum class ground_field_shape : std::uint8_t
	{
		none = 0, // not a field - every row that predates migration 0093
		rect = 1, // field_width x field_height, centred on the aim
		wall = 2, // field_width cells laid ACROSS the cast direction
	};

	// Asked of the stored int before it is converted to ground_field_shape at load.
	[[nodiscard]] inline constexpr bool is_known_field_shape(int shape)
	{
		return shape == static_cast<int>(ground_field_shape::none) ||
		       shape == static_cast<int>(ground_field_shape::rect) ||
		       shape == static_cast<int>(ground_field_shape::wall);
	}

	// A bound on the WIRE, not a game rule (ground_fields.md 9): one message per cell. Enforced at placement;
	// the loader only warns when width x height exceeds it.
	inline constexpr int max_field_cells = 64;

	// One named expression rather than `std::max` open-coded wherever a footprint is needed.
	[[nodiscard]] inline constexpr int strike_box_radius(int scatter_radius, int splash_radius)
	{
		return std::max(scatter_radius, splash_radius);
	}

	// The corridor's per-step splash (spell_outcomes.radius on a line row, user 2026-09-07): a square per step,
	// unioned with the 1999 plus rather than doubled onto it.
	inline constexpr int line_splash_none = 0;
	// Derived, not chosen: a corridor's cost grows as steps x (2*radius+1)^2, and 15x15=225 fits
	// hb::shared::net::max_spell_beats while 17x17=289 does not (static_assert'd in the .cpp).
	inline constexpr int max_line_splash_radius = 7;

	// Direct versus splash (spell_outcomes.splash_damage_pct, user 2026-09-07): the impact tile pays the roll,
	// every other tile that percent of it. The impact tile follows the outcome's shape, never a spell name.
	inline constexpr int splash_damage_pct_none = 0;
	inline constexpr int splash_damage_pct_full = 100;
	// What an outcome built in memory pays, deliberately NOT the column's default (50): 100 is the arithmetic
	// identity. A loaded outcome reads its own column.
	inline constexpr int splash_damage_pct_fallback = splash_damage_pct_full;
	// The floor a non-zero splash rounds up to, so a small roll at a low percentage cannot read as "no splash".
	// Applies only when both the roll and the percentage are already above zero.
	inline constexpr int splash_damage_floor = 1;

	// What one application pays, from the roll (never the band): rounded half away from zero, then floored;
	// 100 returns the roll untouched. Pure for the self-test.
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

	// Did this application take the whole payload? Follows the payload, not the geometry, so an area-only
	// outcome still grants experience on every tile (migration 0084; sql agent, 2026-09-07).
	[[nodiscard]] inline constexpr bool takes_full_payload(int splash_damage_pct, bool direct)
	{
		return direct || splash_damage_pct >= splash_damage_pct_full;
	}

	// One entry of a spell's outcome set (hb_world spell_outcomes): what actually happens, to whom, for how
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
		// Read from `emits_beats`, named for the mode so a stale boolean read fails to compile. Presentation only:
		// it never gates application.
		beat_draw_mode beat_mode = beat_draw_mode::per_tile;
		// Multi-strike (legacy world 0072; spells.md 4.48), read together through is_multi_strike(), never apart.
		int strike_count = strike_count_single;   // >= 1 (schema CHECK), clamped to max_strike_count at load
		int scatter_radius = scatter_radius_none; // >= 0 (schema CHECK), tiles, a half-extent
		// ms added per strike in roll order, on top of the distance ramp (legacy world 0073, user 2026-09-07); 0 is the
		// old derived stagger (see decisions/server-tuning.md).
		int strike_step_ms = strike_step_none_ms; // >= 0 (schema CHECK), clamped to max_beat_offset_ms at load
		// A non-impact tile's share of the impact roll (legacy world 0084, user 2026-09-07): 100 identity, 0 impact
		// only. Damage only; composes with the occupancy graze (spells.md 4.4b).
		int splash_damage_pct = splash_damage_pct_fallback; // 0..100 (schema CHECK), clamped again at load
		// Persistent ground fields (legacy world 0093; ground_fields.md 7): read by outcome_kind::place_field
		// only; all five default to "not a field", the state every pre-0093 row carries.
		ground_field_shape field_shape = ground_field_shape::none;
		// Full tile counts, not half-extents (spells.md 4.49). On a wall, field_width is cells across the cast and
		// field_height is unread; an even width puts the extra cell on the positive side.
		int field_width = 0;
		int field_height = 0;
		// The "one per tile" bucket (ground_fields.md 6a), keyed by group, not spell id, so a Fire Wall over a
		// Fire Field draws one flame. 0 is a real group, not "ungrouped".
		int field_group = 0;
		// Outcome set applied at each cell each tick as if that cell were the aim (0 is refused on place_field). A
		// field needs no outcome kind of its own.
		int field_outcome_set_id = 0;
	};

	// Is this outcome multi-strike, asked one way only? Either field suffices: scatter with count 1 is one
	// random strike, count above 1 with scatter 0 stacks N on the anchor.
	[[nodiscard]] inline constexpr bool is_multi_strike(const spell_outcome_def& outcome)
	{
		return outcome.strike_count > strike_count_single || outcome.scatter_radius > scatter_radius_none;
	}

	// One spell (hb_world spells + its outcome set): whether it may be cast, its cost, sequencing and effect.
	// Its look is the client's data/spells.json via display_id, never validated here.
	struct spell_definition
	{
		// An ARBITRARY key, not the 1999 magic number (spells.md 4.40; legacy world 0060), so nothing hardcodes one.
		// It is also the durable key: hb_player character_spells.spell_id stores it, so an id is never reused.
		int id = 0;
		std::string spell_name;     // canonical internal name, lowercase (localization key + raw fallback)
		std::string display_id;     // client display catalog key; VISUAL ONLY
		int outcome_set_id = 0;     // 0 = the cast does nothing yet

		int behaviour = 0;          // hb::shared::game::spell_behaviour - which resolver runs
		int target_kind = 0;        // hb::shared::game::spell_target
		int area_shape = 0;         // hb::shared::game::spell_area
		// hb::shared::game::damage_element for every spell_hit and field: derived from aspects on legacy world 0112+
		// (display_element_of); `spells.element` only when the damage model is unseeded.
		int element = 0;
		int category = 0;           // hb::shared::game::spell_category

		int required_int = 0;       // INT gates LEARNING; this is the cast-time backstop
		int required_level = 0;
		// First requirement beyond INT and level (legacy world 0096; spells.md 4.50 item 8), 0 = none.
		int required_spirit = 0;
		// The item that must be EQUIPPED to cast it (spells.required_item_id, keyed to items; HB-0388), nullopt =
		// none. Enforced at arm, release and resolve.
		std::optional<int> required_item_id;
		int mana_cost = 0;           // before the caster's worn mana save (shared/game/caster_gear.h)
		int circle = 0;
		bool learnable = true;
		bool buyable = false;
		int learn_cost = 0;

		int cast_ms = 0;            // wind-up; the caster is rooted for it
		int cooldown_ms = 0;
		// spells.duration_ms is retired and not loaded (legacy world 0093): a field's lifetime is the outcome's.

		// Beat ramp: ms of schedule per tile from the caster (legacy world 0066; spells.md 4.45); the damage deadline
		// comes from it. 0 = no ramp, the pre-beat instant resolution. Every loaded spell reads its own column (HB-0314).
		int beat_step_ms = 0;

		int cast_range_tiles = 0;
		int area_x_tiles = 0;       // the CLIENT's ground-preview half-extents. NEVER read to resolve.
		int area_y_tiles = 0;
		int line_start_tiles = 0;   // first line step resolved
		int line_length_tiles = 0;  // last line step resolved
		// Half-width around each step as the 1999 plus; spell_outcomes.radius adds a per-step square unioned with it.
		int line_width_tiles = 0;

		int tick_count = 1;         // 1 reproduces 1999 exactly (one instant resolution)
		int tick_interval_ms = 0;
		int hits_per_tick = 1;
		// Budgets of HITS (damage applications only - a status/removal/heal/restore/item grant spends nothing
		// from either), so a rider sorting after a full cap can still land (user, 2026-09-07). (see decisions/server-tuning.md)
		int max_hits_per_target_per_tick = 0; // 0 = uncapped
		int max_hits_per_target_total = 0;    // 0 = uncapped
		// Most hits ONE strike (4.48) may land on ONE target, restarting each strike; composes with the caps above
		// (legacy world 0073; the user's rule, see decisions/server-tuning.md).
		int max_hits_per_target_per_strike = hits_per_strike_uncapped; // 0 = uncapped
		bool retarget_each_tick = true;       // resolve the target set FRESH at each tick

		bool can_target_self = false;
		bool can_target_friendly = false;
		bool can_target_enemy = true;
		// Cast only with empty hands or a wand in the weapon hand (1999 Game.cpp:17586; HB-0388).
		bool requires_wand = true;
		// Is this spell allowed in a no-damage zone, whatever its outcomes (legacy world 0081; spells.md 4.57/4.57a)?
		// Defaults false, so a spell built in memory refuses rather than admits.
		bool castable_in_no_damage_zone = false;

		std::vector<spell_outcome_def> outcomes; // sorted by ordinal, then by id

		// What a hit carries: the declared aspect and its ancestors, closed once at load (legacy world 0112; spells.md
		// 4.73b). Defaults to magic, as on a pre-0112 hb_world.
		hb::shared::game::aspect_set aspects = hb::shared::game::magic_pass_aspects();

		// localized text by locale (unified localization table, 'spell.<spell_name>.name' / '.description').
		// Held for the cache path and for logs; NEVER resolved server-side onto the wire.
		std::unordered_map<std::string, std::string> names;
		std::unordered_map<std::string, std::string> descriptions;
	};

	// One node of the damage-type forest (hb_world `aspects`, nine rows since 0112: `physical` and `elemental`
	// the roots). The parent is the one column with a mechanism behind it.
	struct aspect_node
	{
		std::string internal_name; // lowercase; the client labels the CODE through lang.json, never this
		int parent_id = 0; // 0 = a root (nullable column; NULL also reads as damage_type::none)
	};

	// A forest as the parent lookup hb::shared::game::aspect_closure_of and damage_model_seeded take: nullopt for a
	// code the forest does not hold.
	struct aspect_parent_lookup
	{
		const std::unordered_map<int, aspect_node>& nodes;

		[[nodiscard]] std::optional<int> operator()(int type_code) const
		{
			const auto node = nodes.find(type_code);
			return node != nodes.end() ? std::optional<int>(node->second.parent_id) : std::nullopt;
		}
	};

	// One entry of the status catalog (hb_world status_effects). A row that only combines the GATE columns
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
		// Ends when the carrier takes a harmful blow (legacy world 0096; spells.md 4.50 item 15): what separates Hold
		// Person from Paralyze.
		bool breaks_on_damage = false;
		// Ends when the carrier begins an incantation, at handle_spell_arm's wind-up (legacy world 0104; user,
		// 2026-09-08, moved from the spend). Separate from breaks_on_attack on purpose.
		bool breaks_on_cast = false;
		// Ends when the carrier commits an attack, a peace-stance or no-damage-zone swing included - the opposite
		// of breaks_on_damage, which reads a zero delta as nothing.
		bool breaks_on_attack = false;
		// Survives its carrier's death (legacy world 0116; spells.md 4.79), never a logout; read only by
		// status_survives_death. Defaults false, the ruling: every status clears at death.
		bool persists_through_death = false;
		// Gates on older systems (legacy world 0101; spells.md 4.50 items 20/22/27), all safe by default.

		// Scrambles chat, read per recipient at delivery (Confuse Language #42; spells.md 4.50 item 22).
		bool jumbles_chat = false;
		// Hides the carrier from enemies, read by the entity streamer so an enemy is never sent the entity at
		// all (Invisibility #32; plans/partial/spells.md 4.50 item 20). Allies and neutrals still see it.
		bool hides_from_enemies = false;
		// Reverses the carrier's movement controls (Illusion Movement #77/#95): a client input flag the server
		// cannot enforce, loaded and read by nothing here.
		bool inverts_movement = false;
		// Speed factor (legacy world 0078): 1.0 normal, 0.5 half speed; status_gates converts it back to an
		// action-time multiplier.
		double speed_modifier_factor = hb::shared::game::speed_modifier_factor_normal;
		int damage_floor_hp = 0;    // 1 = its own ticks never kill (poison's rule)
		// Moves a computed value rather than gating an action (spells.md 4.39): physical_absorb_pct SUMS, protections
		// multiply what each lets through (see world_runtime::catalog_protection_scale).
		int physical_absorb_pct = 0; // HB-0770: percent of a landed physical blow absorbed; SUMS, under the absorb cap
		std::string display_id;     // the AURA art key; VISUAL ONLY, never validated here (like spells.display_id)

		// What this status does to a damage pass of one aspect (legacy world 0078): sparse, an absent entry means the
		// default, and a vector since the damage path reads zero or one.
		struct damage_modifier
		{
			hb::shared::game::damage_type aspect = hb::shared::game::damage_type::none;
			// percent of a matching pass STOPPED: 0 takes it in full (the default), 100 is total immunity.
			int protection_pct = hb::shared::game::magic_protection_pct_none;
			// Scales a pass the carrier DEALS, 1.0 normal: read by world_runtime::catalog_damage_output_scale (Berserk;
			// spells.md 4.50 item 18).
			double damage_modifier_factor = hb::shared::game::damage_modifier_factor_normal;
		};
		std::vector<damage_modifier> damage_modifiers;

		// A status that only DRAWS (an aura): no gate, no tick, no break, no stat, no group and no damage change.
		// Polarity (`positive`) and the stack and reapply columns are display and bookkeeping, so they do not count.
		[[nodiscard]] bool is_visual_only() const
		{
			const bool neutral_modifiers = std::ranges::all_of(
				damage_modifiers, [](const damage_modifier& modifier)
				{
					return modifier.protection_pct == hb::shared::game::magic_protection_pct_none &&
					       modifier.damage_modifier_factor == hb::shared::game::damage_modifier_factor_normal;
				});
			const bool gates_nothing = !blocks_move && !blocks_attack && !blocks_cast && !blocks_pickup &&
			                           !jumbles_chat && !hides_from_enemies && !inverts_movement;
			const bool breaks_nothing = !breaks_on_damage && !breaks_on_cast && !breaks_on_attack;
			const bool changes_nothing = default_tick_ms == 0 && physical_absorb_pct == 0 && damage_floor_hp == 0 &&
			                             exclusive_group == 0 && !persists_through_death &&
			                             speed_modifier_factor == hb::shared::game::speed_modifier_factor_normal;
			return neutral_modifiers && gates_nothing && breaks_nothing && changes_nothing;
		}
	};

	// Loads the spell and status catalogs from hb_world and answers lookups, read-only after load. Its boot
	// validator drops a row whose kind lacks a reference it needs; an `unimplemented` behaviour is kept.
	class spell_service
	{
	public:
		// Loads hb_world spells + spell_outcomes + status_effects, then attaches 'spell.*' text from the
		// unified localization table. Returns false only on a hard failure; an empty catalog is fine (logged).
		[[nodiscard]] bool load(hb::shared::db::database& world);

		[[nodiscard]] const spell_definition* definition_of(int spell_id) const;
		// By internal NAME, for self-tests and authoring lookups (matched with a BINARY compare against a
		// lowercase-only column, so a capitalization drift cannot occur). Stored references use definition_of.
		[[nodiscard]] const spell_definition* definition_of_name(std::string_view spell_name) const;
		[[nodiscard]] const status_effect_definition* status_of(int status_effect_id) const;
		// By internal NAME, a boot-time linear scan, so a self-test reads the shipped row rather than a literal
		// (legacy world 0099 moved Berserk's factor under one).
		[[nodiscard]] const status_effect_definition* status_of_name(std::string_view internal_name) const;
		// One outcome set in (ordinal, id) order, or nullptr: for ground fields (ground_fields.md 7), which
		// snapshot it at placement so a content edit cannot retarget a placed hazard.
		[[nodiscard]] const std::vector<spell_outcome_def>* outcome_set(int set_id) const;

		[[nodiscard]] std::size_t definition_count() const { return m_spells.size(); }
		[[nodiscard]] std::size_t status_count() const { return m_statuses.size(); }
		[[nodiscard]] std::size_t aspect_count() const { return m_aspects.size(); } // nodes in the damage-type forest
		// Did the loader find the 4.73b model seeded (does `aspects` hold the hidden `elemental` group)? False
		// on any hb_world below 0112 - every spell then falls back to magic_pass_aspects().
		[[nodiscard]] bool damage_model_seeded() const { return m_damage_model_seeded; }
		// Every spell, read-only, for the self-tests' claims over all of them. Walk it within one call: a content
		// reload replaces the catalog, so no element reference may be kept across ticks (HB-0253).
		[[nodiscard]] const std::unordered_map<int, spell_definition>& definitions() const { return m_spells; }

		// What the last load dropped or repaired, and whether a read failed (HB-0253: a live reload is judged by it).
		[[nodiscard]] const load_report& report() const { return m_report; }

		// Closes a declared aspect set over its ancestors (legacy world 0112; spells.md 4.73b), depth-bounded since
		// parent_id cannot forbid cycles. Shared with cache_service so both name the same element.
		[[nodiscard]] static hb::shared::game::aspect_set aspect_closure(
			const std::unordered_map<int, aspect_node>& forest, const std::vector<int>& declared);

		// Boot validator for one outcome row: the fault reason, or empty when sound; load() drops a faulted row.
		// Pure and public for self_test_outcome_validator.
		[[nodiscard]] static std::string_view outcome_fault(const spell_outcome_def& outcome);

		// The spell-level pairing (HB-0411): target_kind destination exactly when the set holds a teleport_to_aim
		// outcome. The fault reason, or empty when sound; load() skips a faulted spell. Pure, public for the self-test.
		[[nodiscard]] static std::string_view destination_pairing_fault(const spell_definition& spell);

		// Would a `none` row still draw? A cosmetic spell (Celebrating Light's firework, spells.md 4.50 item 4)
		// needs one that emits a beat, so never make `none` unconditionally illegal.
		[[nodiscard]] static bool cosmetic_outcome_draws(beat_draw_mode mode) { return mode != beat_draw_mode::none; }

#ifdef DEF_CLAUDE_TESTING
		// Adds a synthetic spell to this in-memory catalog (HB-0411: the cast tests need a destination spell whatever
		// the database holds); the rig's catalog is its own, so nothing persists.
		void self_test_install(spell_definition spell)
		{
			m_by_name.emplace(spell.spell_name, spell.id);
			m_spells.insert_or_assign(spell.id, std::move(spell));
		}

		// Adds a synthetic status to this in-memory catalog (HB-0857: a full arrow ward no seeded status gives); the
		// rig's catalog is its own, so nothing persists.
		void self_test_install_status(status_effect_definition status)
		{
			m_statuses.insert_or_assign(status.id, std::move(status));
		}

		// Removes a spell from this in-memory catalog by name (HB-0678: the GM click-teleport must work with no
		// 'teleport' spell loaded); false when none by that name. The rig's catalog is its own, so nothing persists.
		bool self_test_erase(std::string_view spell_name)
		{
			const auto found = m_by_name.find(std::string(spell_name));
			if (found == m_by_name.end())
			{
				return false;
			}
			m_spells.erase(found->second);
			m_by_name.erase(found);
			return true;
		}

		// The validator's table over synthetic rows, pinning the conditional `none` rule by name.
		[[nodiscard]] static bool self_test_outcome_validator();

		// The closure walk and the model's pure rules over synthetic forests: single `elemental`, no stray `magic`,
		// the melee and magic constants, the display projection, unseeded detection, a hostile chain terminating.
		[[nodiscard]] static bool self_test_aspect_closure();

		// The shipped rows read from the catalog, not restated: the thirteen spells 4.73 made Magic and no spell on
		// physical/melee/arrow; below 0112 it asserts the fallback and logs the skip.
		[[nodiscard]] static bool self_test_seeded_aspect_sets(const spell_service& spells);
#endif

	private:
#ifdef DEF_CLAUDE_TESTING
		// self_test_aspect_closure's display-projection rows: a type, the element it must display as, the check.
		struct displayed_as
		{
			hb::shared::game::damage_type type = hb::shared::game::damage_type::none;
			hb::shared::game::damage_element element = hb::shared::game::damage_element::magic;
			std::string_view what;
		};
		// self_test_seeded_aspect_sets' contract rows: a code, its internal name and its parent in legacy world 0112.
		struct contracted_node
		{
			hb::shared::game::damage_type type = hb::shared::game::damage_type::none;
			std::string_view name;
			hb::shared::game::damage_type parent = hb::shared::game::damage_type::none;
		};
#endif

		static constexpr std::string_view unknown_field_shape_fault =
			"place_field names an unknown field_shape (1 = rect, 2 = wall)";

		// --- outcome_fault's per-kind checks; each returns the fault reason, or empty when sound ---
		[[nodiscard]] static std::string_view cosmetic_outcome_fault(const spell_outcome_def& outcome);
		[[nodiscard]] static std::string_view magnitude_fault(const spell_outcome_def& outcome, std::string_view fault);
		[[nodiscard]] static std::string_view apply_status_fault(const spell_outcome_def& outcome);
		[[nodiscard]] static std::string_view pool_outcome_fault(const spell_outcome_def& outcome);
		[[nodiscard]] static std::string_view hp_pool_fault(const spell_outcome_def& outcome);
		[[nodiscard]] static std::string_view create_item_fault(const spell_outcome_def& outcome);
		[[nodiscard]] static std::string_view damage_durability_fault(const spell_outcome_def& outcome);
		[[nodiscard]] static std::string_view place_field_fault(const spell_outcome_def& outcome);

		// Second half of the field gate: is one row legal INSIDE a field's payload set - no caster, no named
		// target, periodic rather than one-shot? Returns the fault reason, or empty when legal.
		[[nodiscard]] static std::string_view field_payload_fault(const spell_outcome_def& outcome);

		std::unordered_map<int, spell_definition> m_spells;             // by spells.id
		std::unordered_map<std::string, int> m_by_name;                 // spell_name -> spells.id
		std::unordered_map<int, status_effect_definition> m_statuses;   // by status_effects.id
		// The damage-type forest (hb_world `aspects`), kept past load only for the boot line and the self-test.
		std::unordered_map<int, aspect_node> m_aspects;                 // by aspects.id (= damage_type)
		// The gate the loader took: true when `aspects` holds the hidden `elemental` group. False means every
		// spell carries magic_pass_aspects() and the boot logged that as an error.
		bool m_damage_model_seeded = false;
		// Every outcome set, kept past load so a set that no spell owns - a field's payload set - stays
		// reachable; a spell instead copies the set it names into its own `outcomes`.
		std::unordered_map<int, std::vector<spell_outcome_def>> m_outcome_sets; // by spell_outcome_sets.id
		load_report m_report;
	};

} // namespace hb::server
