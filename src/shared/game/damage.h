#pragma once

#include "shared/game/spell.h" // damage_element - what a hit DISPLAYS as (display_element_of)

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace hb::shared::game
{

	// WHAT A DAMAGE HIT IS MADE OF (.claude/design/plans/spells.md 4.73b; world.db 0112). One shared vocabulary of
	// damage TYPES, so that a status can protect against one type and scale another WITHOUT a column per
	// type. world.db keys status_effect_damage_modifiers on this, sparsely - and that sparseness is the point:
	// a new type costs an enum value and a seed row, never a migration, a column, a struct member and a code
	// path.
	//
	// THE MODEL, AS THE USER SETTLED IT ON 2026-09-10:
	//
	//     Physical                             > Melee, Arrow
	//     Magic, Fire, Ice, Earth, Lightning   - five BASE TYPES, each its own, with no sub-types
	//
	// A HIT CARRIES A SET, AND A RULE KEYS ON ONE MEMBER OF IT. A sword swing carries {melee, physical}, a
	// Fireball carries {fire, elemental}, Heal carries {magic, elemental}. A modifier row keys on ONE type and
	// applies if the hit carries it, which is what makes this expandable: Berserk is a row on `physical` and
	// reaches every melee hit and every future arrow, and a future Fire Protection is a row on `fire`.
	//
	// `elemental` IS A HIDDEN GROUP, AND IT EXISTS FOR ONE REASON: the double-dip 4.73 found. Magic Protection
	// means "any element", and seeding that as five 50% rows would let a hit carrying two elements keep 25%.
	// Every element's closure holds `elemental` exactly once, so a rule meaning "any element" is ONE row and
	// matches once. It is NEVER displayed, never named in a tooltip, and never a type a player or a designer
	// reasons about - which is 4.73b's whole difference from 4.73a, where the same parent was a visible
	// "Spell".
	//
	// SPELL IS NOT A TYPE. A spell is simply a hit that carries an element and no Physical. A Fireball is Fire
	// and does NOT additionally carry Magic: Magic Protection reaches it through `elemental`, and a Magic floor
	// on every cast would make every spell match any future rule keyed on the Magic element specifically -
	// which is exactly the targeting precision this model exists to give. ONE DIRECTION ONLY: a Physical hit
	// may carry an element as a SECOND hit (a fire sword lands {melee, physical} and then {fire, elemental},
	// each judged by its own rules); a spell never carries Physical, and spell_service refuses a declaration
	// that would.
	//
	// A PAIRING IS A SECOND HIT, NOT AN EXTRA TYPE (the user, 2026-09-07, unchanged by 4.73b): "A melee weapon
	// has a physical damage type always. It can also then be paired with a single elemental damage type. This
	// would act as a secondary damage pass". A tag on one number cannot carry its own chance roll and status
	// rider; a second hit can - and one combined hit could not be half-blocked, which is what makes the
	// physical / not-physical line drawable at all.
	//
	// CODES ARE STABLE AND ARE NEVER RENUMBERED OR REISSUED: they are stored in world.db (aspects.id,
	// spell_aspects, status_effect_damage_modifiers.damage_type) and 1-4 ride the wire as damage_element. A new
	// type takes the next free number - 20 - and is APPENDED, never inserted. There is deliberately no
	// upper-bound CHECK on the column (world.db 0055's rule: SQLite cannot relax one without a table rebuild),
	// so a ceiling here would make every new type a rebuild. world.db 0112 is the authority for the numbers
	// because it is the thing that persists them; an enum here that disagreed would be a database read through
	// the wrong names, which is why spell_service's seeded self-test asks the forest for each code BY NAME.
	//
	// NOT LOCALIZED and never displayed raw: the client turns a code into a label through 'lang.json' as a
	// 'damage.type.*' enum-code string, exactly as it already does for item types and factions - except
	// `elemental`, which has no label because nothing ever shows it.
	enum class damage_type : std::uint16_t
	{
		none = 0, // never a modifier row - this schema reserves 0 for "none" everywhere
		// --- THE FIVE ELEMENTS, every one a child of `elemental`. 1-4 are damage_element's codes, and that is
		//     load-bearing: a spell displays as its element's code, with Magic mapped to 0 ---
		earth = 1,
		lightning = 2, // `air` until world.db 0112 - every spell genuinely filed under air was lightning
		fire = 3,
		ice = 4,       // `water` until world.db 0112 - every spell genuinely filed under water was ice
		// --- PHYSICAL, the base of every hit that was not cast ---
		physical = 5,
		magic = 6,     // the fifth element and the DEFAULT one: what a spell naming no other element is
		// --- RETIRED BY world.db 0112 (spells.md 4.73b, which closes 4.70 and supersedes 4.63's forest) ---
		//
		// KEPT DECLARED, UNDER A NAME THAT SAYS SO, rather than deleted. 0112 DELETES their `aspects` rows and
		// no table carries any of them after it - but world.db 0111 persisted all eight and logs from that era
		// name them, so a code that vanished from this list is a code somebody hands out again, and an old row
		// or log line would then read through the wrong name. The `retired_` prefix is also what freed `ice`
		// for code 4: two enumerators cannot share a name.
		//
		// NOTHING PRODUCES THEM AND NOTHING MAY KEY ON THEM. No hit carries a retired type, so a modifier row
		// on one reduces and scales nothing; spell_service warns at boot about any row that does.
		retired_poison = 7,   // folded into `earth` (poison and impact now share it - 4.73's recorded merge)
		retired_electric = 8, // folded into `lightning`
		retired_blood = 9,    // Bloody Shock Wave is Magic
		retired_shadow = 10,  // carried by no spell, ever
		retired_light = 11,   // carried by no spell, ever
		// A DELIVERY UNDER `physical`, and a leaf forever. No ranged path exists yet, so nothing produces it and
		// Arrow Protection's live 50% on it reaches nothing - asserted by name in the self-test.
		arrow = 12,
		retired_energy = 13,  // 0111's "neutral"; every spell that carried it is Magic
		retired_burn = 14,    // folded into `fire`
		retired_ice = 15,     // 0111's sub-element under `water`; the element itself is now `ice` (4)
		// 16 `stone` and 17 `force` were RESERVED by 4.63 and never declared. They are not declared now either,
		// and they are NOT free: codes 7 through 17 are never reissued, which is why the next type is 20.
		//
		// --- APPENDED BY world.db 0112 ---
		melee = 18,     // every swing in the game - world_runtime's three melee sites carry melee_pass_aspects()
		elemental = 19, // THE HIDDEN GROUP over the five elements (see the opening paragraph); never displayed
	};

	// THE FOUR DISPLAYED CODES ARE SHARED WITH damage_element, and the day they are not a spell displays as an
	// element its hits do not carry. Pinned at compile time because nothing at runtime could notice: both
	// sides would still be valid enum values.
	static_assert(static_cast<int>(damage_type::earth) == static_cast<int>(damage_element::earth) &&
	                  static_cast<int>(damage_type::lightning) == static_cast<int>(damage_element::lightning) &&
	                  static_cast<int>(damage_type::fire) == static_cast<int>(damage_element::fire) &&
	                  static_cast<int>(damage_type::ice) == static_cast<int>(damage_element::ice),
	              "the four non-Magic elements must keep damage_element's codes");

	// THE FIVE ELEMENTS, as a list for the two things that have to name them all: the boot's check that every
	// one of them sits under `elemental` in the seeded forest, and the self-test that asserts the same.
	inline constexpr std::array<damage_type, 5> all_elements = {damage_type::magic, damage_type::earth,
	                                                            damage_type::lightning, damage_type::fire,
	                                                            damage_type::ice};

	// IS THIS A CODE world.db 0112 RETIRED? A row keyed on one matches nothing, and the loader says so.
	[[nodiscard]] constexpr bool is_retired_damage_type(damage_type type)
	{
		switch (type)
		{
		case damage_type::retired_poison:
		case damage_type::retired_electric:
		case damage_type::retired_blood:
		case damage_type::retired_shadow:
		case damage_type::retired_light:
		case damage_type::retired_energy:
		case damage_type::retired_burn:
		case damage_type::retired_ice:
			return true;
		default:
			return false;
		}
	}

	// HOW MANY TYPES ONE HIT MAY CARRY. It bounds the HIT, not the vocabulary - `damage_type` above has no
	// ceiling for the same reason world.db's `aspects.id` carries no upper-bound CHECK, and this number does
	// not give it one. A hit is small by construction: an element's closure is two entries and a melee swing
	// is two, so every set actually built today is two entries. Eight leaves room for a spell declaring
	// several elements in a struct that still never allocates.
	inline constexpr std::size_t max_pass_aspects = 8;

	// WHAT ONE HIT CARRIES - the SET this file's opening paragraph describes.
	//
	// A FIXED-CAPACITY INLINE SET, so a set can be built on the damage path without an allocation and copied
	// into a snapshot (a pending cast, a placed field) by assignment. Deliberately NOT a bitmask: a mask
	// would put a hard ceiling on the type CODE space - the one thing world.db 0055's rule about CHECK
	// constraints was careful to leave open - in exchange for an AND that a two-entry linear scan already
	// wins on any real modifier list, which is empty for every status but a few.
	//
	// ORDER IS INSERTION ORDER AND CARRIES NO MEANING. Membership is the only question anything asks: a
	// modifier row keys on ONE type and applies if the hit carries it, so the types of a hit compose
	// commutatively and there is nothing for an ordering to decide.
	class aspect_set
	{
	public:
		constexpr aspect_set() = default;

		// TRUE WHEN THE TYPE IS PRESENT AFTER THE CALL, whether it was already there or was just stored, so
		// adding the same type twice is a no-op and never an error - a closure walk reaching one type by two
		// routes is normal (two declared elements both reach `elemental`). FALSE means the set was FULL and the
		// type was dropped, which a loader must say out loud: a silently truncated set is a protection that
		// stops working for no visible reason.
		constexpr bool add(damage_type type)
		{
			if (type == damage_type::none)
			{
				return false; // `none` is reserved everywhere in this schema and is never carried
			}
			if (contains(type))
			{
				return true;
			}
			if (m_count >= max_pass_aspects)
			{
				return false;
			}
			m_items[m_count] = type;
			++m_count;
			return true;
		}

		// THE UNION, with add's semantics per member: TRUE when every member of `other` is present afterwards.
		// It is how a spell declaring several elements accumulates their closures without double-counting the
		// `elemental` they share - which is the double-dip guard, expressed as a set operation.
		constexpr bool add_all(const aspect_set& other)
		{
			bool every = true;
			for (const damage_type type : other)
			{
				every = add(type) && every;
			}
			return every;
		}

		[[nodiscard]] constexpr bool contains(damage_type type) const
		{
			for (std::size_t index = 0; index < m_count; ++index)
			{
				if (m_items[index] == type)
				{
					return true;
				}
			}
			return false;
		}

		// THE SAME MEMBERS, IN ANY ORDER - insertion order carries no meaning (above), so this is the only honest
		// equality. It is how the self-tests assert that a seeded closure IS one of the code constants below,
		// which is the check that keeps "what the forest says" and "what a swing carries" from drifting apart.
		[[nodiscard]] constexpr bool same_members(const aspect_set& other) const
		{
			if (m_count != other.m_count)
			{
				return false;
			}
			for (std::size_t index = 0; index < m_count; ++index)
			{
				if (!other.contains(m_items[index]))
				{
					return false;
				}
			}
			return true;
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

	// HOW FAR A PARENT WALK MAY GO BEFORE IT GIVES UP. The seeded forest is ONE deep (fire -> elemental, melee
	// -> physical), so this is several times the headroom it needs, and it is the bound that makes the walk
	// safe rather than lucky. Moved here from spell_service.h with the walk itself, so the server's catalog and
	// the client-cache projection share one bound as well as one walk.
	//
	// NOT A TUNABLE, AND DELIBERATELY NOT IN combat_config. It exists so that something cannot go wrong -
	// SQLite refuses self-parenting with a CHECK but cannot express "no cycles", so one bad row could
	// otherwise hang the boot loop - and a number whose only job is to bound a loop is not a balance dial.
	//
	// GROWTH IS LOUD, NOT SILENT: spell_service walks the forest once at boot and names, by type, any chain
	// that reaches this bound, so the number is corrected here rather than discovered as a protection that
	// half works.
	inline constexpr int max_aspect_parent_depth = 4;

	// ONE DECLARED TYPE'S CHAIN MUST NOT BE ABLE TO FILL A HIT'S SET BY ITSELF - it adds at most
	// max_aspect_parent_depth entries, so this is the relationship between the two bounds and the reason
	// neither can be moved without looking at the other. A set that one element could fill would silently
	// drop the SECOND element of any spell that ever declares two.
	static_assert(max_aspect_parent_depth < static_cast<int>(max_pass_aspects),
	              "max_aspect_parent_depth must leave room in an aspect_set for a second declared type");

	// THE CLOSURE OF ONE DECLARED TYPE through a parent relation: the type, its parent, its parent's parent,
	// and so on up to a root. `parent_of(code)` answers std::optional<int> - EMPTY when the code is not in the
	// forest at all, 0 when it is a root (NULL `parent_id` reads as 0, and a parent of `none` is no parent).
	//
	// ONE WALK FOR BOTH CONSUMERS, which is the reason it is a template in a shared header: spell_service
	// computes each spell's set with it at boot, and cache_service projects the same spell's displayed element
	// into the client cache with it on every rebuild. Two walks would be two answers the day one of them is
	// edited.
	//
	// BOUNDED, AND THAT IS THE WHOLE POINT OF THE LOOP SHAPE. `add` already de-duplicates, so a cycle adds
	// nothing new after its first lap and the bound is what ends it; a chain deeper than the bound loses only
	// the ancestors past it, which spell_service has already warned about by name. A code missing from the
	// forest still carries ITSELF - it is the one thing the declaring row actually says - and simply has no
	// ancestors, which the element test below then refuses as a spell's type.
	template <typename parent_lookup>
	[[nodiscard]] constexpr aspect_set aspect_closure_of(int declared, const parent_lookup& parent_of)
	{
		aspect_set carried;
		int current = declared;
		for (int depth = 0; depth < max_aspect_parent_depth; ++depth)
		{
			if (current <= static_cast<int>(damage_type::none))
			{
				break; // a root's parent, or a NULL that read as 0
			}
			carried.add(static_cast<damage_type>(current));
			const std::optional<int> parent = parent_of(current);
			if (!parent.has_value())
			{
				break; // not in the forest: the ancestors that ARE reachable are still the truth about the hit
			}
			current = *parent;
		}
		return carried;
	}

	// IS THE 4.73b MODEL SEEDED IN THIS FOREST? It is when the hidden `elemental` group exists, and that is the
	// property every rule below actually depends on - Magic Protection is keyed on it and every element must
	// close over it. A world.db below 0112 has no such node (0111's forest has `magic` as a root and no group;
	// older databases have no forest at all), so this is FALSE there and the loaders take their unseeded path.
	template <typename parent_lookup>
	[[nodiscard]] constexpr bool damage_model_seeded(const parent_lookup& parent_of)
	{
		return parent_of(static_cast<int>(damage_type::elemental)).has_value();
	}

	// THE SCHEMA THAT SEEDS IT, named for the boot error and nothing else. The GATE is the data probe above,
	// not this number: the probe asks the question the code depends on, and a number is only the migration
	// that is expected to have answered it.
	inline constexpr int damage_model_world_schema = 112;

	// MAY A SPELL CARRY THIS? A hit is a spell's when it carries an element and no Physical (4.73b: "a spell
	// never carries Physical"). Asked of each declared type's closure at load, so a `spell_aspects` row naming
	// `melee`, `arrow`, `physical`, `elemental` itself, or a code the forest does not hold is REFUSED rather
	// than handing a mage Berserk's doubling or a ward authored for bows.
	//
	// THREE TERMS, AND THE THIRD IS NOT REDUNDANT. `elemental` proves the closure went through the group, no
	// `physical` is the one-direction rule, and ONE OF THE FIVE ELEMENTS is what stops a row declaring the
	// hidden group by itself: {elemental} alone would pass the first two, match Magic Protection, and display
	// as nothing a player could name. A future sub-element under `fire` still passes, because its closure
	// carries `fire`.
	[[nodiscard]] constexpr bool is_elemental_pass(const aspect_set& carried)
	{
		if (!carried.contains(damage_type::elemental) || carried.contains(damage_type::physical))
		{
			return false;
		}
		for (const damage_type element : all_elements)
		{
			if (carried.contains(element))
			{
				return true;
			}
		}
		return false; // the hidden group alone names no element
	}

	// THE MAGIC ELEMENT'S HIT: {magic, elemental}. Three things carry exactly this, and all three are the same
	// judgement - "this is Magic, the default element":
	//
	//   - a spell that declares no element (4.73: "Magic being the default for utility spells");
	//   - EVERY spell on a world.db below 0112, where the forest is not read. This is what keeps Magic
	//     Protection working there: an 0111 database keys the ward on `magic` and a 0112 one on `elemental`,
	//     and this set carries both, so the fallback cannot be the thing that silently unprotects anybody;
	//   - a PERIODIC STATUS TICK, which has no type of its own (`status_effects` has no type column) and was
	//     judged as `magic` before 0112 - so a poison tick is still halved by Magic Protection exactly as it was.
	//
	// A CODE CONSTANT RATHER THAN A DATA WALK, because the fallback has to exist precisely when the data does
	// not. spell_service's seeded self-test asserts the seeded forest's own closure of `magic` equals it.
	[[nodiscard]] constexpr aspect_set magic_pass_aspects()
	{
		aspect_set carried;
		carried.add(damage_type::magic);
		carried.add(damage_type::elemental);
		return carried;
	}

	// A MELEE SWING'S HIT: {melee, physical}, carried by all three melee sites in world_runtime.cpp.
	//
	// THE SET AND NOT A BARE `melee`, and that is the entire difference between Berserk working and not.
	// Berserk's row is on `physical`; a bare `melee` would match no row, and the swing would silently stop
	// doubling. There is deliberately no one-type form of the protection and output walks any more, so a
	// call site cannot hand either walk a code without its closure.
	//
	// A CODE CONSTANT for the same reason magic_pass_aspects is one: a swing is produced by code, not declared
	// by a row, and it must keep working on a database whose forest predates `melee`. The seeded self-test
	// asserts the forest's own closure of `melee` equals it, so the two cannot drift apart unnoticed.
	[[nodiscard]] constexpr aspect_set melee_pass_aspects()
	{
		aspect_set carried;
		carried.add(damage_type::melee);
		carried.add(damage_type::physical);
		return carried;
	}

	// WHAT A HIT DISPLAYS AS: the element it carries, with Magic - and anything carrying no other element -
	// displayed as damage_element::magic (0). It is what spell_definition::element and the client cache row's
	// `element` hold on a seeded world.db, so the ink on a damage number is decided by the same data as the
	// wards that judge the hit.
	//
	// A SPELL DECLARING SEVERAL ELEMENTS DISPLAYS ITS LOWEST CODE, which is arbitrary and is said to be:
	// nothing seeds two today (0112 declares exactly one per spell), a display value has room for one, and
	// spell_service warns at boot about any spell whose display is lossy for that reason. Magic loses to any
	// other element, because Magic is what a spell is when it names no other.
	[[nodiscard]] constexpr damage_element display_element_of(const aspect_set& carried)
	{
		if (carried.contains(damage_type::earth))
		{
			return damage_element::earth;
		}
		if (carried.contains(damage_type::lightning))
		{
			return damage_element::lightning;
		}
		if (carried.contains(damage_type::fire))
		{
			return damage_element::fire;
		}
		if (carried.contains(damage_type::ice))
		{
			return damage_element::ice;
		}
		return damage_element::magic;
	}

	// WHAT IS ACTUALLY WIRED TODAY, so nobody reads the model above as a promise. Rewritten for world.db 0112
	// (2026-09-10) and measured against the call sites, not against the design - this is the paragraph people
	// read to find out what is real, and an earlier version of it was wrong in both halves.
	//
	// A MELEE SWING carries melee_pass_aspects(), {melee, physical}, at all three melee sites in
	// world_runtime.cpp: the player's swing (its output scale read at the swing COMMIT, so breaks_on_attack
	// cannot eat the boon that paid for it), the creature-on-player swing and the creature-on-creature swing.
	// Berserk's row is on `physical` and reaches all three through that closure.
	//
	// A SPELL carries the closure of what it declares. spell_service reads `aspects` and `spell_aspects` at
	// boot and computes each spell's set ONCE into spell_definition::aspects - every declared element and its
	// ancestors, with NO floor: Fireball is {fire, elemental}; Heal and Magic Missile are {magic, elemental}. A
	// declaration that is not an element (is_elemental_pass) is refused with a boot warning, and a spell left
	// with no element is Magic. The set is read at four sites: the beat resolver's damage arithmetic and its
	// status-rider gate, and the ground field tick's two equivalents, where the field holds a SNAPSHOT of the
	// set it was placed with.
	//
	// A SPELL'S DISPLAYED ELEMENT is display_element_of(its set) - in spell_definition::element, which every
	// spell_hit and every placed field carries, and in the client cache row, which cache_service projects with
	// the same closure. `spells.element` is not read on a seeded world.db.
	//
	// A PERIODIC STATUS TICK carries magic_pass_aspects(): judged as the Magic element, because a status has no
	// type column yet and a tick inherits nothing from the spell that applied it. When a status gains a type of
	// its own, a poison carrying `earth` will be judged as Earth and only the value that line is handed moves.
	//
	// THE STATUS CACHE ROW'S magic_protection_pct is the status's `elemental` row, which is where 0112 keys
	// Magic Protection (50) and Absolute Magic Protection (100).
	//
	// BELOW world.db 0112 THE MODEL IS NOT SEEDED, and spell_service says so at boot as an ERROR. On an 0111
	// database Magic Protection is keyed on `magic` (6) while a spell's closure through 0111's forest carries
	// no `magic` at all, so reading that forest would leave every spell unprotected with no symptom anywhere.
	// Below 0112 the forest is therefore NOT read: every spell carries magic_pass_aspects(), which a ward keyed
	// on EITHER code catches; the displayed element falls back to `spells.element`; and the cache projects the
	// `magic` row. The failure direction is "the elements do nothing", never "the wards stop working".
	//
	// STILL UNREACHED, and each for its own reason:
	//   `arrow`         - declared and produced by nothing: there is no ranged path. Arrow Protection's live
	//                     50% on it is authored and catches nothing.
	//   `melee`         - produced, and keyed on by nothing yet. Carrying it is what makes a future Melee-only
	//                     rule one seed row rather than a code change.
	//   a SECOND HIT    - an enchanted weapon's {fire, elemental} after its {melee, physical}. No weapon pairing
	//                     is built.
	//   retired codes   - produced by nothing and stored nowhere after 0112; a boot warning names any modifier
	//                     row still keyed on one.

} // namespace hb::shared::game
