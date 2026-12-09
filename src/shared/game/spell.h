#pragma once

#include "shared/game/attack_reach.h"

#include <cstdint>

namespace hb::shared::game
{

	// The spell system's shared enum codes, assigned by legacy world 0055 and STABLE (wire, cache blob, database); a new
	// value takes the next number. Never displayed raw: labels come from lang.json (spells.md 4.2).

	// THE PROTECTION CONVENTION (user, 2026-09-07; spells.md 4.39): how much a victim is protected against one
	// aspect - 0 none, 100 immune. Inverted and renamed in legacy world 0078; absence always means no protection.
	// the percent-stopped range of any protection row (magic, arrow): 0 none, 100 immune
	constexpr int protection_pct_none = 0;
	constexpr int protection_pct_immune = 100;
	constexpr int magic_protection_pct_none = 0;   // protects against nothing - the default everywhere
	constexpr int magic_protection_pct_immune = 100; // total immunity, and only ever when authored outright

	// THE FACTOR CONVENTION (user, 2026-09-07): a REAL where 1.0 is unchanged. An absent column reads 0.0, so every
	// load path tests presence and repairs to these normals - never read a factor with a bare cell_real.
	constexpr double speed_modifier_factor_normal = 1.0;
	constexpr double damage_modifier_factor_normal = 1.0;
	// a floor on one row (a database older than the > 0 CHECK); immobility is blocks_move, never a factor of 0
	constexpr double speed_modifier_factor_floor = 0.01;
	// THE SLOWEST STACKED SLOWS CAN MAKE ANYTHING (user, 2026-09-07; spells.md 4.54): bounds the composed product,
	// never one factor, so two slows never equal paralysis. No ceiling on the increase side.
	constexpr double speed_modifier_factor_composed_minimum = 0.25;
	// Damage has no such hazard and a genuine meaning at zero ("deals nothing"), so its floor is 0.0 and the
	// hb_world CHECK is >= 0 rather than > 0. The asymmetry between the two is deliberate, not an oversight.
	constexpr double damage_modifier_factor_floor = 0.0;
	// the damage factor bounds a column on the per-aspect modifier table (damage.h), read by world_runtime's
	// status_damage_output_scale (Berserk, spells.md 4.50 item 18)

	// Which RESOLVER runs when a cast lands. An enum of IMPLEMENTED BEHAVIOUR: a new value needs code on
	// both sides, so a spell seeded as `unimplemented` casts nothing and is greyed in the book.
	enum class spell_behaviour : std::uint16_t
	{
		unimplemented = 0, // seeded but not built: refused at cast, greyed in the book
		ice_linear = 1,    // the 1999 DEF_MAGICTYPE_ICE_LINEAR: a Bresenham corridor, then an area, then the
		                   // aim tile, with a freeze rider on the corridor (Blizzard)
		// no bespoke geometry: the outcome set applies at the aim point, each row's target + radius choosing its tiles
		direct = 2,
	};

	// What a cast is AIMED at - decides the client's cursor and what a click means.
	enum class spell_target : std::uint16_t
	{
		self = 0,
		entity = 1,
		ground = 2,
		direction = 3,
		// the aim names the tile the CASTER is moved to (Teleport, HB-0411): exactly the spells whose outcome set holds a
		// teleport_to_aim outcome, in both directions (spell_service::destination_pairing_fault)
		destination = 4,
	};

	// The shape FAMILY of the CLIENT'S ground preview; the resolver reads spell_outcomes.radius, never these
	// (spells.md 4.32).
	enum class spell_area : std::uint16_t
	{
		point = 0,
		rect = 1,
		disc = 2,
		line = 3,
		line_plus = 4, // a corridor whose every step covers a four-arm plus (the 1999 line walk)
	};

	// THE ELEMENT A PAYLOAD DISPLAYS AS: the 1999 Attr codes, renamed by spells.md 4.73b and never renumbered. 0 IS
	// MAGIC; derived from the damage types from legacy world 0112 on (damage.h display_element_of).
	enum class damage_element : std::uint8_t
	{
		magic = 0,
		earth = 1,
		lightning = 2,
		fire = 3,
		ice = 4,
	};

	// What KIND of spell this is. Deliberately not a boolean: a boolean collapses support and defensive
	// together, losing heal-versus-shield. The no-damage-zone refusal is `category == offensive`.
	enum class spell_category : std::uint16_t
	{
		support = 0,
		offensive = 1,
		defensive = 2,
	};

	// What one outcome DOES, shared with items (spells.md 4.8); satiate_hunger is items-only, kept so the two
	// vocabularies stay number-identical.
	enum class outcome_kind : std::uint16_t
	{
		none = 0,
		damage = 1,
		heal = 2,
		restore_pool = 3,
		drain_pool = 4,
		satiate_hunger = 5, // items only
		apply_status = 6,
		remove_status = 7,
		create_item = 8,
		summon = 9,
		teleport = 10,
		resurrect = 11,
		// place a persistent ground field (.claude/design/plans/completed/ground_fields.md; legacy world 0093): the only outcome with
		// a lifetime, carrying shape, cadence and a payload set; inert while field_shape is 0
		place_field = 12,
		// return a target's HP and MP to the CASTER ALONE (Scan, spells.md 4.60): reads state and changes nothing;
		// resistable as in 1999, and the numbers go out raw for the client to compose
		scan_vitals = 13,
		// a REMOTE PICKUP of a tile's top ground item into the caster's bag (Possession, spells.md 4.50 item 29), through
		// the ordinary pickup path; it acts on the tile, so occupancy is irrelevant
		steal_ground_item = 14,
		// take magnitude percent of max durability off `quantity` random worn pieces (Armor Break, spells.md 4.50 item
		// 31); breaking is the system wear path's rule, never re-implemented here
		damage_durability = 15,
		// move the CASTER to the AIMED tile, same map, landing exactly there or not at all (Teleport, HB-0411); spells
		// only - items carry item_effect, which has no such kind - and the row parameterizes nothing
		teleport_to_aim = 16,
	};

	// WHY A GROUND-FIELD CELL WENT AWAY (.claude/design/plans/completed/ground_fields.md 8): `expired` plays the outro,
	// `left_area` drops the instance with none.
	enum class field_vanish_reason : std::uint8_t
	{
		expired = 0,     // the cell's lifetime ran out - play the outro
		removed = 1,     // taken off the tile early (a newer field of the same group replaced it)
		left_area = 2,   // it is still burning; it simply left this observer's interest area - no outro
	};

	// WHICH VITAL POOL an outcome moves (legacy world 0058; spells.md 4.38 gap 1). `heal` is HP-only and ignores it, so
	// restore_pool with pool = hp is a deliberate redundancy.
	enum class stat_pool : std::uint16_t
	{
		none = 0, // the column's default: an outcome whose kind does not move a pool
		hp = 1,
		mp = 2,
		sp = 3,
	};

	// WHO an outcome lands on. The resolver turns this plus spell_outcomes.radius into a tile set.
	enum class outcome_target : std::uint16_t
	{
		caster = 0,
		target_entity = 1,
		target_tile = 2,
		area_around_target = 3,
		area_around_caster = 4,
		line_caster_to_target = 5,
		// HB-0883 (Blizzard): one rolled list of impact tiles per cast - a corridor band, then 4 picks in a 2x2 around
		// the aim - read by every row of the set with this target; radius is each impact's splash ring
		impact_line = 6,
		// God's Hand: the walk from tile 1 up to the ray_impact zone, each tile once; the step tile is direct, its
		// minor-axis sides out to radius are splash. Never the zone's tiles, never the caster.
		ray_band = 7,
		// God's Hand: the square of radius around the aim, centre direct and ring splash, landing as one beat at the
		// end of the ray. Never the caster.
		ray_impact = 8,
	};

	// Does this integer name an outcome_target? Ask it BEFORE casting a column value.
	[[nodiscard]] inline constexpr bool is_known_outcome_target(std::int64_t code)
	{
		return code >= static_cast<std::int64_t>(outcome_target::caster) &&
		       code <= static_cast<std::int64_t>(outcome_target::ray_impact);
	}

	// Is this target one of the ray's two (God's Hand)? Such rows never strike their caster.
	[[nodiscard]] inline constexpr bool is_ray_outcome_target(int code)
	{
		return code == static_cast<int>(outcome_target::ray_band) || code == static_cast<int>(outcome_target::ray_impact);
	}

	// What happens when a status is re-applied (per status). The set is closed and contiguous; test the INTEGER with
	// is_known_reapply_policy before casting, since a u8 cast wraps.
	enum class reapply_policy : std::uint8_t
	{
		refuse = 0,    // the 1999 default: a second application on an already-affected target is dropped
		refresh = 1,   // keep the magnitude, extend the expiry
		overwrite = 2, // replace magnitude, expiry, cadence and source outright (the 1999 poison)
		stack = 3,     // add a stack (up to max_stacks) and refresh the expiry
		// keep the HIGHER magnitude and the LATER expiry (spells.md 4.81; legacy world 0117); stacks untouched
		strongest = 4,
	};

	// Does this integer name a reapply_policy? See the enum: ask it BEFORE casting a column value.
	[[nodiscard]] inline constexpr bool is_known_reapply_policy(std::int64_t code)
	{
		return code >= static_cast<std::int64_t>(reapply_policy::refuse) &&
		       code <= static_cast<std::int64_t>(reapply_policy::strongest);
	}

	// Which caster stat scales an outcome's ROLL, in the canonical stat order. MAG is potency; INT is access, not
	// damage (spells.md 4.6).
	enum class stat_code : std::uint16_t
	{
		none = 0,
		strength = 1,
		vitality = 2,
		dexterity = 3,
		intelligence = 4,
		magic = 5,
		spirit = 6,
		agility = 7,
	};

	// What one spell_hit reports. Distinguishes the three 1999 outcomes that all look like "zero damage"
	// and are not the same thing, so the client can say "resisted" rather than showing a silent nothing.
	enum class spell_hit_result : std::uint8_t
	{
		resisted = 0, // the target's roll beat the payload: no damage at all, not reduced damage
		landed = 1,   // the payload applied (amount may legitimately be 0)
		immune = 2,   // invulnerable target, or a no-damage zone
		evaded = 3,   // a creature heading back after a leash pull: nothing applied (HB-0272)
	};

	// The result carried by spell_learned; learning is PERMANENT (spells.md 4.17). Grown additively for the magic
	// shop (magic-shop.md sect. 7); `refused` covers a fault no narrower code names.
	enum class spell_learn_result : std::uint8_t
	{
		learned = 0,
		refused = 1,         // refused for a reason no narrower code names (a persistence fault)
		not_enough_gold = 2, // the carried gold is below spells.learn_cost
		int_too_low = 3,     // INT below spells.required_int, read exactly as the cast gate reads it
		spirit_too_low = 4,  // SPI below spells.required_spirit
		already_known = 5,   // the spell is already in the character's book
		not_for_sale = 6,    // spells.buyable = 0 (a reward-only spell)
		not_available = 7,   // no spell shop open with that NPC, out of range, or the shop does not list it
		level_too_low = 8,   // RESERVED - required_level is neither shown nor gated in v1, so never sent
	};

} // namespace hb::shared::game
