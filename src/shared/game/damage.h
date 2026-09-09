#pragma once

#include <array>
#include <cstddef>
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
	// --- THE ASPECT FOREST'S THREE (world.db 0111; design/plans/spells.md 4.63) ---
	//
	// APPENDED AFTER `arrow`, AND MIGRATION 0111 IS THE AUTHORITY FOR THE NUMBERS because it is the thing
	// that persists them - an enum here that disagreed would not be a second opinion, it would be a
	// database read through the wrong names. Their parents live in world.db's `aspects` table, not here:
	// the forest is DATA, so adding a sub-element is an INSERT and touches no code.
	//
	// `energy` COULD NOT TAKE 5. 4.63 calls it "the floor of the elemental axis", which reads like a fifth
	// element and invites the code after `water` - but 5 is `physical` and has been since this file was
	// written, and re-pointing it would silently re-aim every future physical modifier row. It costs
	// nothing to avoid: `energy` is a CHILD OF `magic` rather than a sixth element ("a root exists in the
	// world without a caster; a child of `magic` does not"), so its position carries no meaning.
	energy = 13, // THE NEUTRAL: undifferentiated casting, and what the 25 spells that read as blank carry
	burn = 14,   // fire's lingering half; the `burn` status has existed since world.db 0088
	ice = 15,    // water's; the `chilled` status since 0077
	// TWO NAMES ARE RESERVED AND DELIBERATELY NOT DECLARED, because nothing carries them and a member
	// nothing produces is the "declared and unreachable" state this file's note below exists to track:
	//
	//   `stone` (16) under `earth` - earth's impact half. Tremor, Spike Field, Earth Shock Wave,
	//                                Earthworm Strike and Armor Break are not poison; 4.63 calls this
	//                                "the one real gap".
	//   `force` (17) under `magic` - "physical magic", which cannot be called `physical` because that name
	//                                is the mundane root, and one name under two parents is the exact
	//                                collision the forest exists to prevent.
	//
	// Recording them here is what stops 16 and 17 being handed out to something else. Seeding either is an
	// aspects row and one enum value, in that order.
};

// HOW MANY ASPECTS ONE PASS MAY CARRY. It bounds the PASS, not the vocabulary - `damage_type` above has
// no ceiling for the same reason world.db's `aspects.id` carries no upper-bound CHECK, and this number
// does not give it one. A pass is small by construction: a spell declares one flavour today, the forest
// is two deep, and `magic` is one more, so the sets actually built are three entries at most. Eight
// leaves room for a spell declaring three unrelated flavours in a struct that still never allocates.
inline constexpr std::size_t max_pass_aspects = 8;

// WHAT ONE DAMAGE PASS CARRIES - the SET this file's opening paragraph has described since it was
// written, given a type now that something actually produces one (world.db 0111).
//
// A FIXED-CAPACITY INLINE SET, so a set can be built on the damage path without an allocation and copied
// into a snapshot (a pending cast, a placed field) by assignment. Deliberately NOT a bitmask: a mask
// would put a hard ceiling on the aspect CODE space - the one thing world.db 0055's rule about CHECK
// constraints was careful to leave open - in exchange for an AND that a two-entry linear scan already
// wins on any real modifier list, which is empty for every status but one.
//
// ORDER IS INSERTION ORDER AND CARRIES NO MEANING. Membership is the only question anything asks: a
// modifier row keys on ONE aspect and applies if the pass carries it, so the aspects of a pass compose
// commutatively and there is nothing for an ordering to decide.
class aspect_set
{
public:
	constexpr aspect_set() = default;

	// TRUE WHEN THE ASPECT IS PRESENT AFTER THE CALL, whether it was already there or was just stored, so
	// adding the same aspect twice is a no-op and never an error - a closure walk reaching one aspect by
	// two routes is normal. FALSE means the set was FULL and the aspect was dropped, which a loader must
	// say out loud: a silently truncated set is a protection that stops working for no visible reason.
	constexpr bool add(damage_type aspect)
	{
		if (aspect == damage_type::none)
		{
			return false; // `none` is reserved everywhere in this schema and is never carried
		}
		if (contains(aspect))
		{
			return true;
		}
		if (m_count >= max_pass_aspects)
		{
			return false;
		}
		m_items[m_count] = aspect;
		++m_count;
		return true;
	}

	[[nodiscard]] constexpr bool contains(damage_type aspect) const
	{
		for (std::size_t index = 0; index < m_count; ++index)
		{
			if (m_items[index] == aspect)
			{
				return true;
			}
		}
		return false;
	}

	[[nodiscard]] constexpr std::size_t size() const { return m_count; }
	[[nodiscard]] constexpr bool empty() const { return m_count == 0; }
	[[nodiscard]] constexpr bool full() const { return m_count >= max_pass_aspects; }

	[[nodiscard]] constexpr const damage_type* begin() const { return m_items.data(); }
	[[nodiscard]] constexpr const damage_type* end() const { return m_items.data() + m_count; }

private:
	std::array<damage_type, max_pass_aspects> m_items{};
	std::size_t m_count = 0;
};

// THE SET EVERY CAST CARRIES BEFORE ITS OWN ROW IS CONSULTED, and the one aspect that is not stored per
// spell: world.db 0111 keeps `magic` out of `spell_aspects` because every row in `spells` is cast, so
// seeding it would state a constant sixty-four times. It is supplied here instead - 4.63: "everything
// CAST carries it", which is why Magic Protection reduces all spellcasting.
//
// IT IS ALSO THE WHOLE ANSWER ON AN UNMIGRATED WORLD.DB. Neither aspect table exists before 0111, so
// every spell's set is exactly this, which is precisely the pre-0111 behaviour.
[[nodiscard]] inline constexpr aspect_set cast_aspect_floor()
{
	aspect_set set;
	set.add(damage_type::magic);
	return set;
}

// WHAT IS ACTUALLY WIRED TODAY, so nobody reads the list above as a promise. Rewritten 2026-09-09, and
// the paragraph it replaces was WRONG IN BOTH HALVES of its last sentence - it said the melee sites
// named no aspect and that `physical` was therefore unreachable, while world_runtime.cpp:4109, :4298 and
// :4327 had been passing `physical` since Berserk landed, which is exactly what makes its doubling real.
// This is the paragraph people read to find out what is real, so keep it measured against the call
// sites rather than against the last design that was written down.
//
// `physical` IS PRODUCED, at all three melee sites: the player swing's output scale (world_runtime.cpp
// :4109, hoisted to the swing commit so breaks_on_attack cannot eat the boon that paid for it), the
// creature-on-player swing (:4298) and the creature-on-creature swing (:4327). All three name the same
// aspect deliberately, so they cannot drift apart later.
//
// A SPELL PRODUCES ITS OWN SET, not a bare `magic` (world.db 0111, spells.md 4.63). `spell_service`
// reads `aspects` and `spell_aspects` at boot and computes the CLOSURE ONCE per spell into
// spell_definition::aspects - the declared aspect, every ancestor of it through `aspects.parent_id`, and
// `magic` because the pass was cast at all. Lightning Bolt is {magic, air, electric}; Magic Missile is
// {magic, energy} and carries no `air`. That set is stamped on four sites: the beat resolver's damage
// arithmetic (the caster's output scale and the victim's protection) and its status-rider gate, and the
// ground field tick's two equivalents, where the field carries a SNAPSHOT of the set it was placed with
// for the same reason it snapshots its payload.
//
// NEVER PER CAST. The closure is a load-time walk over a two-deep forest, depth-bounded because SQLite
// cannot express "no cycles" in a CHECK; nothing on the damage path walks a parent or asks a database.
//
// A WORLD.DB OLDER THAN 0111 HAS NEITHER TABLE, and then every spell carries exactly
// cast_aspect_floor() - {magic} - which is byte-for-byte the behaviour before the forest landed. The
// failure direction is "the forest does nothing", never "every spell is suddenly electric".
//
// STILL UNREACHED, and each for its own reason:
//   `arrow`   - declared and produced by nothing. A bow shot is {physical, arrow} in this file's design
//               and {physical} in the code, because there is no ranged path yet; the elemental weapon
//               pairing that would make a SECOND pass ({fire} with no `magic`, since it was not cast)
//               does not exist either. Arrow Protection is authorable today and would catch nothing.
//   `stone`,  - reserved, not even enum members (see the note in the enum).
//   `force`
//   A STATUS'S OWN PERIODIC TICK still asks `magic` alone (world_runtime.cpp's tick sweep). A status
//   carries no aspect of its own yet - `status_effects` has no aspect column and 0111 added none - so a
//   poison ticking inside you is judged as magic. When the aspect set reaches the STATUS row, a poison
//   carrying {earth, poison} and no `magic` will correctly walk past a magic ward, and that is a later
//   phase of 4.63 rather than a gap in this one. Nothing slips past today: every periodic status in the
//   catalogue is applied through a spell outcome.

} // namespace hb::shared::game
