#pragma once

#include <cstdint>

namespace hb::shared::game
{

	// The spell system's shared enum codes. Every value here is ASSIGNED BY world.db migration 0055 (its
	// column comments are the authoring record) and mirrored here as the single source of truth for both
	// sides of the wire - the item.h precedent. Codes are STABLE and are never renumbered: they ride the
	// wire, they sit in the spell cache blob, and they are stored in the database.
	//
	// Values are added as the spell that needs them is seeded rather than all at once, so an enum here
	// lists only what exists. A new resolver / outcome takes the next free number.
	//
	// NOT localized and never displayed: the client turns a code into a label through 'lang.json' (a
	// client-authored enum-code string), while the spell's own NAME and DESCRIPTION are SERVER-authored
	// content and reach the client through the loc_spell cache resource. See .claude/design/plans/spells.md 4.2.

	// THE CAST-RANGE FLOOR. A spell reaches at least as far as the player can see - a RULE that holds for
	// every spell, not per-spell data, so it lives here as one number both sides read rather than in 65 rows
	// that could drift apart. Applied as a FLOOR (max(loaded, this)), never an override, which keeps the
	// `spells.cast_range_tiles` column meaningful for a spell deliberately SHORTER than the view: a touch
	// spell, or a self-cast.
	//
	// Why 13: at the 4:3 regression baseline (640x480 logical, 32 px tiles) the view spans 20x15 tiles, so
	// the farthest visible tile is chebyshev 10 across and the corner is ~12.2. The client's own
	// base_render_radius_tiles is 14, recording the farthest corner at ~12.7. 13 covers the visible area with
	// a little margin.
	//
	// KNOWN AND DELIBERATELY NOT SOLVED: "what you can see" is resolution-dependent - renderer::ui_width()
	// widens with the window aspect, so a 21:9 window genuinely sees further than 4:3 and the server cannot
	// know the client's window. The rule can only be honoured against the 4:3 baseline as one fixed server
	// number; anything per-client would let window size buy range.
	//
	// APPLIED IN TWO PLACES and they MUST agree: the cast gate (server/spell_service.cpp, which decides) and
	// the spell cache row (shared/net/cache_service.cpp, which is what the client's book and ground preview
	// display). Flooring only one of them reproduces exactly the divergence a live mana edit produced on
	// 2026-09-06 - the book promising one number while the gate enforces another.
	constexpr int spell_view_range_tiles = 13;

	// THE PROTECTION CONVENTION (the user, 2026-09-07: "magic_protection_pct, 100 = full immunity, 0 full
	// damage" / "Same for all"). The value is HOW MUCH THE VICTIM IS PROTECTED against one damage aspect: 0
	// takes the pass exactly as rolled, 50 halves it, 100 is total immunity. The bounds live here because
	// three places must agree on them and are in three different files - the catalog loader that reads the
	// rows (server/spell_service.cpp), the resolver that applies them (server/world_runtime.cpp), and the
	// cache loader that ships one of them to the client's tooltip (shared/net/cache_service.cpp).
	// See .claude/design/plans/spells.md 4.39, and shared/game/damage.h for what an ASPECT is.
	//
	// IT MEANT THE EXACT OPPOSITE UNTIL world.db 0078, and saying so is the whole point of this paragraph.
	// It was a column, `magic_damage_pct`, holding the percent of damage TAKEN, where 100 was unchanged and 0
	// was immunity - so every number in it inverted. IT WAS RENAMED WITH THE MEANING, deliberately and as a
	// rule rather than a courtesy: anything that inverts and keeps its name is read wrong by every comment
	// around it, by every future reader, and by us in six months. The rename is also what made the deploy
	// safe, because an old binary cannot find the new name and a new one cannot find the old - neither can
	// silently read the other's numbers under the other's meaning.
	//
	// 0078 THEN MOVED IT OFF status_effects ENTIRELY, into status_effect_damage_modifiers keyed by
	// (status_effect_id, damage_type), so a status can protect against several aspects at different strengths
	// and a new element costs a row rather than a column. `magic_protection_pct` and `arrow_protection_pct`
	// never shipped as columns; they exist only as rows on `magic` and `arrow`.
	//
	// NO PROTECTION IS THE DEFAULT ON EVERY PATH THAT CAN FAIL, and the inversion is what makes that free. A
	// status whose row is missing, unreadable or out of range must protect against NOTHING - and an absent row
	// (or an absent table, on an unmigrated world) already means exactly that. Under the old meaning the same
	// absence meant blanket spell immunity and had to be repaired away on every path that could see it; the
	// safe value and the failure value are now the same, so there is nothing left to get wrong.
	//
	// NOTE the neighbouring speed and damage numbers are NOT protections and follow the FACTOR convention
	// immediately below instead: they have no "immune" end to their range to point 100 at.
	constexpr int magic_protection_pct_none = 0;   // protects against nothing - the default everywhere
	constexpr int magic_protection_pct_immune = 100; // total immunity, and only ever when authored outright

	// THE FACTOR CONVENTION, for what a status SCALES rather than protects against (the user, 2026-09-07:
	// "we should treat it as a floating percentage. 1.0 = default, no reduction - 0.5 => 50% reduction. 1.5
	// => 50% increase"). A factor is a REAL where 1.0 is unchanged, below it is less and above it is more;
	// `speed_modifier_factor` (a column on status_effects) and `damage_modifier_factor` (a column on the
	// per-aspect modifier table) are both this shape. REAL is a deliberate departure from this schema's
	// integer-percentage convention and it is the user's explicit instruction - it also removes the rounding
	// an integer percentage forces on a value like two-thirds.
	//
	// THE UNSAFE DEFAULT IS BACK, IN A NEW PLACE, and it is the reason these constants exist rather than a
	// bare 1.0 at each site. A protection's safe value is 0 and an absent row reads as 0, so 0078 made that
	// whole class of bug impossible. A FACTOR's safe value is 1.0 and an absent column still reads as 0.0 -
	// which is an infinite action time for speed and "deals nothing" for damage. So every load path must test
	// the column's PRESENCE and repair it, exactly the way magic_damage_pct had to be repaired before 0078
	// retired that trap. Same trap, different column: never read a factor with a bare cell_real.
	constexpr double speed_modifier_factor_normal = 1.0;
	constexpr double damage_modifier_factor_normal = 1.0;
	// A FLOOR, not a game rule. world.db CHECKs speed_modifier_factor > 0 because a factor of 0 is an
	// infinite action time and a division by zero one line later; a database older than that CHECK can still
	// hold one, so the loader clamps here as well. 0.01 is "a hundred times slower" - far past anything
	// authorable as a slow, with nothing sane between it and zero. Immobility is blocks_move / blocks_attack
	// and never a factor of 0.
	constexpr double speed_modifier_factor_floor = 0.01;
	// THE SLOWEST ANYTHING CAN BE MADE BY STACKING, and a GAME RULE rather than an arithmetic guard (the
	// user, 2026-09-07: "a minimum of 0.25 speed would avoid the full stop"). Speed factors compose
	// CUMULATIVELY - the product of every live status - so without a floor enough slows approach a
	// standstill; this bounds the PRODUCT at quarter speed, four times the normal action time, and a further
	// slow past it changes nothing. It applies once, to the composed result, and never to an individual
	// factor: one row may still author whatever the world.db CHECK (> 0) admits.
	//
	// NOT the same thing as speed_modifier_factor_floor above, which bounds what ONE row may claim on a
	// database older than that CHECK. This one is the design's answer to "two slows should not equal
	// paralysis": immobility stays the exclusive job of blocks_move (Hold Person, Paralyze).
	//
	// There is deliberately NO ceiling on the increase direction - none was asked for, and nothing authors a
	// factor above 1.0 today.
	constexpr double speed_modifier_factor_composed_minimum = 0.25;
	// Damage has no such hazard and a genuine meaning at zero ("deals nothing"), so its floor is 0.0 and the
	// world.db CHECK is >= 0 rather than > 0. The asymmetry between the two is deliberate, not an oversight.
	constexpr double damage_modifier_factor_floor = 0.0;
	// NOTE the two damage_modifier_factor_* constants bound a column on the per-aspect modifier table rather
	// than on status_effects (see shared/game/damage.h). The value is loaded, range-checked AND read - by
	// world_runtime's status_damage_output_scale, which is Berserk (spells.md 4.50 item 18). It was a declared
	// forward slot until that landed; what is still true is that NO ROW seeds anything but 1.0, so the
	// composition returns exactly normal on every live status.

	// Which RESOLVER runs when a cast lands. An enum of IMPLEMENTED BEHAVIOUR: a new value needs code on
	// both sides, so a spell seeded as `unimplemented` casts nothing and is greyed in the book.
	enum class spell_behaviour : std::uint16_t
	{
		unimplemented = 0, // seeded but not built: refused at cast, greyed in the book
		ice_linear = 1,    // the 1999 DEF_MAGICTYPE_ICE_LINEAR: a Bresenham corridor, then an area, then the
		                   // aim tile, with a freeze rider on the corridor (Blizzard)
		// NO BESPOKE GEOMETRY: the outcome set is applied at the aim point, each outcome row's own target +
		// radius deciding its own tiles. This is what MOST of the catalogue is - a single-target hit, a hit
		// with splash, a self-cast restore - and it exists because `behaviour` is read in exactly ONE place
		// (the cast gate's "is it non-zero" refusal) and nothing dispatches on it. A spell that needs a walk
		// the outcome targets cannot express - the 1999 line walk - takes its own value, as ice_linear does.
		direct = 2,
	};

	// What a cast is AIMED at - decides the client's cursor and what a click means.
	enum class spell_target : std::uint16_t
	{
		self = 0,
		entity = 1,
		ground = 2,
		direction = 3,
	};

	// The shape FAMILY of a spell's footprint; the geometry columns on `spells` parameterize it. NOTE this
	// is the CLIENT'S ground-preview shape - the resolver reads spell_outcomes.radius, never these
	// (.claude/design/plans/spells.md 4.32: two columns both carry an area and they are not interchangeable).
	enum class spell_area : std::uint16_t
	{
		point = 0,
		rect = 1,
		disc = 2,
		line = 3,
		line_plus = 4, // a corridor whose every step covers a four-arm plus (the 1999 line walk)
	};

	// THE ELEMENT A PAYLOAD DISPLAYS AS - the book row's element line and the floating damage number's ink.
	// The 1999 Attr column's five codes, RENAMED BY .claude/design/plans/spells.md 4.73b AND NOT RENUMBERED: the codes
	// ride the wire (spell_hit.element, spell_cache_row.element) and sit in every client's content cache, so
	// only the names moved - none -> magic, air -> lightning, water -> ice.
	//
	// 0 IS MAGIC, A REAL ELEMENT, AND NO LONGER "NO ELEMENT". Magic is the default element of a spell that
	// names no other (4.73: "Magic being the default for utility spells"), so Heal, Magic Missile and every
	// ward display as Magic. Nothing on the server reads 0 as an absence. A periodic status tick still sends
	// 0, and there the field is UNREAD: a tick carries spell_id 0, and spell_id - never the element - is what
	// tells a reader the hit was not a spell.
	//
	// DERIVED, NOT STORED, on a world.db at 0112 or later: the server projects it from the spell's damage type
	// set (shared/game/damage.h display_element_of), and `spells.element` is read only on an older database.
	// It is damage_type's first four codes with Magic mapped to 0, which is why a spell's displayed element
	// and the types its hits carry cannot disagree once the model is seeded.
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

	// What one outcome DOES. SHARED with items rather than a spell silo (.claude/design/plans/spells.md 4.8) - the
	// 1999 game built two vocabularies and then needed a bridge outcome whose only job was to jump between
	// them. `satiate_hunger` is ITEMS ONLY (no spell feeds you); it is held here so the two vocabularies
	// stay number-identical and a later merge is a rename.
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
		// PLACE A PERSISTENT GROUND FIELD (.claude/design/plans/ground_fields.md; world.db migration 0093). The six
		// 1999 type-14 spells - Fire Wall, Fire Field, Poison Cloud, Spike Field, Ice Storm, Cloud Kill -
		// leave a hazard on the map that outlives the cast and acts on whoever is standing in it.
		//
		// IT IS THE ONLY OUTCOME THAT PLACES SOMETHING WITH A LIFETIME, and that is why it is a kind rather
		// than a flag on `damage`: the row carries a SHAPE (spell_outcomes.field_shape / field_width /
		// field_height), a LIFETIME and a CADENCE (its own duration_ms / tick_ms), and a REFERENCE to the
		// outcome set applied at each cell on each tick (field_outcome_set_id). None of those mean anything
		// on any other kind, and every one of them is inert while field_shape is 0 - which is what every row
		// written before migration 0093 carries.
		//
		// THE RESOLVER'S ONLY ENTRY IS `kind == place_field`, so a world.db that has the five columns but no
		// row carrying 12 places nothing. Schema may therefore land ahead of this binary safely.
		place_field = 12,
		// ASK THE SERVER WHAT A TARGET'S HP AND MP ARE, and answer the CASTER ALONE (Scan, #67 - spells.md
		// 4.60). The first outcome in the catalogue whose whole purpose is to RETURN DATA rather than to
		// change the world: it damages nothing, applies nothing and leaves nothing behind.
		//
		// IT IS ITS OWN KIND BECAUSE EVERY EXISTING ONE MOVES SOMETHING. `none` is the cosmetic outcome and
		// is defined as applying nothing at all; a restore of 0 is still a write on a pool; and there is no
		// kind anywhere in this list that reads state. Folding it into one of them would have made "does this
		// outcome change the world" unanswerable from the row.
		//
		// IT IS RESISTABLE ON PURPOSE - the 1999 handler gates it behind bCheckResistingMagicSuccess
		// (Game.cpp:19379-19398) and that is the only counterplay the spell has, so `chance_pct` is read here
		// exactly as it is on a damage row.
		//
		// THE VALUES GO OUT RAW AND UNFORMATTED. 1999 built the literal string " Player: %s HP:%d MP:%d."
		// server-side; our localization splits by ORIGIN, so the server sends numbers plus the entity id and
		// the client composes them from a lang.json template.
		scan_vitals = 13,
		// PULL THE TOP GROUND ITEM OFF A TILE INTO THE CASTER'S BAG (Possession, #26 - spells.md 4.50 item 29).
		// The user: *"takes any top ground item and pulls it into their inventory as if they were standing on
		// the tile and using pickup. This includes when another player is standing on said item. It's like a
		// thief spell."*
		//
		// NOT MIND CONTROL, and the name is the 1999 spell's, not a description of what it does. It is a REMOTE
		// PICKUP, and it takes the ordinary pickup path rather than a second one - the same code that answers
		// bag caps, stack merging, currency exemption, durability restoration and the ground-item broadcast. A
		// spell that minted its own copy of that would drift from it within a month.
		//
		// IT IS ITS OWN KIND RATHER THAN A create_item BECAUSE IT MOVES AN INSTANCE THAT ALREADY EXISTS.
		// create_item mints something out of nothing and is audited as such; this takes a specific ground
		// instance, with its own wear and quantity, and destroys it exactly where it stood.
		//
		// IT ACTS ON A TILE, NOT ON A VICTIM. The tile is the whole target - "including when another player is
		// standing on said item" is the user saying occupancy is irrelevant - so it resolves above the occupant
		// loop, in the same place a tile-targeted create_item does, and works on empty ground.
		steal_ground_item = 14,
		// SHATTER DURABILITY ON A VICTIM'S WORN GEAR (Armor Break, #66 - spells.md 4.50 item 31). The user:
		// *"This deals a small amount of damage but deals 25% total per item durability on 3 random items. So 4
		// strikes of this can potentially strip an item off of the player."*
		//
		// TWO NUMBERS, AND BOTH ARE EXISTING COLUMNS: magnitude is the PERCENT OF MAXIMUM durability taken off
		// each piece (so "25% total per item"), and quantity is HOW MANY worn pieces are picked at random. The
		// damage half is a separate `damage` row on the same spell, which is why this kind carries no damage of
		// its own - "a small amount of damage" is a damage outcome and does not need a second spelling.
		//
		// THE BREAK IS NOT ITS BUSINESS. An item worn to zero unequips itself, and that is a SYSTEM rule at the
		// point durability reaches zero (the user, 2026-09-08: "The auto-unequip should be at system level
		// because we don't want players walking around with broken armor and still using them"). This outcome
		// simply spends durability through the same wear path ordinary combat does and inherits the rule; it
		// must never re-implement it.
		damage_durability = 15,
	};

	// WHY A GROUND-FIELD CELL WENT AWAY (ground_field_vanished.reason, .claude/design/plans/ground_fields.md 8).
	// A shared enum code for the same reason spell_hit_result is one: it rides the wire and the client
	// turns it into behaviour rather than text.
	//
	// THE CLIENT BEHAVIOUR IS THE WHOLE POINT OF THE FIELD EXISTING. A ground item needed no such code
	// because an icon has no outro; a field's art has one, and playing it at the wrong moment is a lie:
	// `expired` plays the outro, `left_area` must drop the instance with NO outro at all, or walking away
	// from a burning wall plays it dying while it is still burning behind you.
	enum class field_vanish_reason : std::uint8_t
	{
		expired = 0,     // the cell's lifetime ran out - play the outro
		removed = 1,     // taken off the tile early (a newer field of the same group replaced it)
		left_area = 2,   // it is still burning; it simply left this observer's interest area - no outro
	};

	// WHICH VITAL POOL an outcome moves (world.db spell_outcomes.pool, migration 0058). Without it
	// "restore stamina" and "restore mana" are the same row - restore_pool / drain_pool carried no selector
	// at all (.claude/design/plans/spells.md 4.38, gap 1).
	//
	// `heal` (outcome_kind 2) is HP-ONLY and does not read this column: it is implemented, working, and used
	// by Blizzard's neighbours, so a restore_pool with pool = hp is a deliberate REDUNDANCY rather than a
	// second HP path. The alternative was rewriting a working resolver to gain nothing.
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
	};

	// What happens when a status is applied to something that already carries it. Per-status, because the
	// 1999 game used overwrite for poison and refuse for everything else.
	//
	// THE SET IS CLOSED AND CONTIGUOUS, refuse THROUGH strongest. A code outside it is authoring, or a schema that has
	// run ahead of this code, and never a sixth behaviour: spell_service::load disables the status that authors one
	// (hard rule 9). Ask is_known_reapply_policy of the INTEGER before casting - this enum is a u8, so a cast wraps 260
	// onto strongest and 256 onto refuse.
	enum class reapply_policy : std::uint8_t
	{
		refuse = 0,    // the 1999 default: a second application on an already-affected target is dropped
		refresh = 1,   // keep the magnitude, extend the expiry
		overwrite = 2, // replace magnitude, expiry, cadence and source outright (the 1999 poison)
		stack = 3,     // add a stack (up to max_stacks) and refresh the expiry
		// keep the HIGHER magnitude and the LATER expiry, so a re-cast only ever worsens the status for its carrier
		// (spells.md 4.81; Poison and Burn from world.db 0117). The source and cadence ride with the magnitude kept - the
		// arrival's on a tie - and a tick already due is never pushed back. Stacks are untouched.
		strongest = 4,
	};

	// Does this integer name a reapply_policy? See the enum: ask it BEFORE casting a column value.
	[[nodiscard]] inline constexpr bool is_known_reapply_policy(std::int64_t code)
	{
		return code >= static_cast<std::int64_t>(reapply_policy::refuse) &&
		       code <= static_cast<std::int64_t>(reapply_policy::strongest);
	}

	// Which caster stat scales an outcome's ROLL (spell_outcomes.scale_stat). MAG is the potency stat; INT
	// is access and reliability and must not be confused for a damage stat (.claude/design/plans/spells.md 4.6).
	// The order matches the seven primary stats' canonical order everywhere else in the project.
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
	};

	// The result carried by spell_learned. Learning is PERMANENT: this message NEVER revokes
	// (.claude/design/plans/spells.md 4.17). Castability is derived as `learned AND int >= required_int`.
	//
	// GROWN ADDITIVELY for the Wizard Tower magic shop (.claude/design/plans/completed/magic-shop.md sect. 7), the way the cast
	// notices were split on 2026-09-09: `learned` and `refused` keep their values, so a reader that only knows
	// those two still reads every message truthfully. The shop's learn gate answers the FIRST failure in the
	// order world_runtime::spell_learn_gate pins, and `refused` survives as the answer to a refusal no code
	// below names - today only a server-side persistence fault after every gate passed.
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
