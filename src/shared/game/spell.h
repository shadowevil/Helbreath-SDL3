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
// content and reach the client through the loc_spell cache resource. See design/plans/spells.md 4.2.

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

// A status's `magic_damage_pct` is a MULTIPLIER on incoming SPELL damage: 100 leaves the hit exactly as
// rolled, 70 takes 70% of it (Magic Protection's 30% cut), 0 is total immunity. The bounds live here
// because three places must agree on them and are in three different files - the catalog loader that
// reads the column (server/spell_service.cpp), the resolver that multiplies by it
// (server/world_runtime.cpp), and the cache loader that ships it to the client's tooltip
// (shared/net/cache_service.cpp). See design/plans/spells.md 4.39.
//
// UNCHANGED IS THE DEFAULT ON EVERY PATH THAT CAN FAIL, and that is not a nicety: a status whose column
// is missing, unreadable or out of range must reduce nothing. A zero-valued default would turn an
// un-migrated database into blanket spell immunity - the loudest possible failure, arrived at silently.
constexpr int magic_damage_pct_unchanged = 100;
constexpr int magic_damage_pct_immune = 0;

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
// (design/plans/spells.md 4.32: two columns both carry an area and they are not interchangeable).
enum class spell_area : std::uint16_t
{
	point = 0,
	rect = 1,
	disc = 2,
	line = 3,
	line_plus = 4, // a corridor whose every step covers a four-arm plus (the 1999 line walk)
};

// The elemental school of a payload: the 1999 Attr column. Picks the element colour in the spell book
// and on the floating damage number, and (later) the target's per-element absorb.
enum class damage_element : std::uint8_t
{
	none = 0,
	earth = 1,
	air = 2,
	fire = 3,
	water = 4,
};

// What KIND of spell this is. Deliberately not a boolean: a boolean collapses support and defensive
// together, losing heal-versus-shield. The no-damage-zone refusal is `category == offensive`.
enum class spell_category : std::uint16_t
{
	support = 0,
	offensive = 1,
	defensive = 2,
};

// What one outcome DOES. SHARED with items rather than a spell silo (design/plans/spells.md 4.8) - the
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
};

// WHICH VITAL POOL an outcome moves (world.db spell_outcomes.pool, migration 0058). Without it
// "restore stamina" and "restore mana" are the same row - restore_pool / drain_pool carried no selector
// at all (design/plans/spells.md 4.38, gap 1).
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
enum class reapply_policy : std::uint8_t
{
	refuse = 0,    // the 1999 default: a second application on an already-affected target is dropped
	refresh = 1,   // keep the magnitude, extend the expiry
	overwrite = 2, // replace magnitude and expiry outright (poison)
	stack = 3,     // add a stack (up to max_stacks) and refresh the expiry
};

// Which caster stat scales an outcome's ROLL (spell_outcomes.scale_stat). MAG is the potency stat; INT
// is access and reliability and must not be confused for a damage stat (design/plans/spells.md 4.6).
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
// (design/plans/spells.md 4.17). Castability is derived as `learned AND int >= required_int`.
enum class spell_learn_result : std::uint8_t
{
	learned = 0,
	refused = 1, // refused AT LEARN TIME (INT, level, gold, already known)
};

} // namespace hb::shared::game
