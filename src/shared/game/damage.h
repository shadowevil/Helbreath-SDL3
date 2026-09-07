#pragma once

#include <cstdint>

namespace hb::shared::game
{

// WHAT A DAMAGE PASS IS MADE OF. One shared vocabulary of damage ASPECTS, so that a status can protect
// against one aspect and scale another WITHOUT a column per aspect. world.db keys
// status_effect_damage_modifiers on this, sparsely - and that sparseness is the point: a twelfth aspect
// costs an enum value and a seed row, never a migration, a column, a struct member and a code path.
//
// AN ASPECT IS SOMETHING A PASS CARRIES, NOT A CATEGORY IT BELONGS TO. One pass carries a SET of them: a
// sword swing is {physical}, a bow shot is {physical, arrow} because arrow IS a kind of physical (the
// user, 2026-09-07: "Arrow is a physical type"), and a Fire Ball is {magic, fire}. A MODIFIER ROW KEYS ON
// ONE ASPECT AND APPLIES IF THE PASS CARRIES IT, which is what makes this expandable: Arrow Protection is
// a row on `arrow` and a future Fire Protection is a row on `fire`, and a flaming arrow is reduced by
// both without either having been written knowing the other exists.
//
// A PAIRING IS A SECOND PASS, NOT AN EXTRA ASPECT. This is the distinction that decides the whole shape,
// and it is the user's (2026-09-07): "A melee weapon has a physical damage type always. It can also then
// be paired with a single elemental damage type. This would act as a secondary damage pass, not just an
// addition, because that damage pass will most likely want to have chances to apply specific status
// effects or do something specific." So a flaming sword is NOT one pass tagged {physical, fire} - it is
// {physical} and then {fire}, the second with its own magnitude, its own chance roll and its own status
// rider. A tag on one number cannot carry a chance and a rider; a pass can. At most ONE elemental pairing
// per weapon - "a single elemental damage type" - so this is never a list.
//
// THE NUMBERING EXTENDS damage_element (spell.h) AND DOES NOT RESTART IT. earth/air/fire/water keep the
// codes they already have, because spells.element is already seeded with them and already on the wire to
// the client's content cache. Renumbering would create a SECOND element vocabulary whose codes disagree
// with the first, and the day something asks "does this water spell hit a water protection" it would
// answer wrongly and silently. So damage_element is exactly damage_type restricted to its first five
// values, a spell's element converts by doing nothing at all, and zero stored rows move. The cost is that
// the members are not in the order the user typed them, which was never the request - the MEMBERS were,
// and so was "expandable with little effort".
//
// CODES ARE STABLE AND ARE NEVER RENUMBERED: they are stored in world.db and they key the modifier table.
// A new aspect takes the next free number and is APPENDED, never inserted. There is deliberately no
// upper-bound CHECK on the column (world.db 0055's rule: SQLite cannot relax one without a table
// rebuild), so a ceiling here would make every new element a rebuild.
//
// NOT LOCALIZED and never displayed raw: the client turns a code into a label through 'lang.json' as a
// 'damage.type.*' enum-code string, exactly as it already does for item types and factions.
enum class damage_type : std::uint16_t
{
	none = 0, // never a modifier row - this schema reserves 0 for "none" everywhere
	// --- identical to damage_element, and that is load-bearing (see above) ---
	earth = 1,
	air = 2,
	fire = 3,
	water = 4,
	// --- the aspects that had no element code, appended in the order they were agreed ---
	physical = 5, // every swing in the game: the three mitigated_damage sites in world_runtime
	magic = 6,    // every damaging spell today, whatever its flavour looks like on screen
	poison = 7,
	electric = 8,
	blood = 9,
	shadow = 10,
	light = 11,
	// A DELIVERY RATHER THAN AN ELEMENT, and the one member that is not a kind of damage in its own right:
	// a bow shot carries {physical, arrow}, never {arrow} alone. It is a member rather than a second
	// "delivery" axis on the modifier table because exactly one value would ever use that axis, and 1999's
	// Arrow Protection is its own protection rather than a variety of armour.
	arrow = 12,
};

// WHAT IS ACTUALLY WIRED TODAY, so nobody reads the list above as a promise.
//
// Only `magic` is ever produced. The spell resolver's damage outcome is the only source of a typed pass,
// and every damaging spell produces the same aspect regardless of what it looks like. The three melee
// sites do not name an aspect at all yet, so `physical` is declared and unreachable.
//
// PHYSICAL vs MAGIC NEEDS NO PLUMBING WHEN IT COMES: the two paths never meet before the amount is
// decided, so the aspect is a compile-time constant at each site and a helper simply takes it as an
// argument. EVERY OTHER ASPECT DOES need plumbing, and this is the gap worth knowing about - ONE code
// path resolves every damaging spell, so a fire spell and an ice spell are indistinguishable where the
// number is rolled. Until an aspect arrives as DATA on the spell row or the outcome row, a `fire`
// modifier row is unreachable by construction: it can be authored and nothing will ever produce it.

} // namespace hb::shared::game
