#pragma once

#include "shared/game/item.h"  // item_effect - the element absorb kinds (element_of_absorb_kind)
#include "shared/game/spell.h" // damage_element - what a hit DISPLAYS as (display_element_of)

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace hb::shared::game
{

	// WHAT A DAMAGE HIT IS MADE OF (spells.md 4.73b; legacy world 0112): a SET of types, and a modifier row keys on one;
	// the hidden `elemental` makes "any element" one row. Codes are stable and never reissued - the next is 20.
	enum class damage_type : std::uint16_t
	{
		none = 0, // never a modifier row - this schema reserves 0 for "none" everywhere
		// --- THE FIVE ELEMENTS, every one a child of `elemental`. 1-4 are damage_element's codes, and that is
		//     load-bearing: a spell displays as its element's code, with Magic mapped to 0 ---
		earth = 1,
		lightning = 2, // `air` until legacy world 0112 - every spell genuinely filed under air was lightning
		fire = 3,
		ice = 4,       // `water` until legacy world 0112 - every spell genuinely filed under water was ice
		// --- PHYSICAL, the base of every hit that was not cast ---
		physical = 5,
		magic = 6,     // the fifth element and the DEFAULT one: what a spell naming no other element is
		// --- RETIRED BY legacy world 0112 (spells.md 4.73b): kept declared so no code is reissued; nothing produces them,
		// and spell_service warns about any modifier row keyed on one ---
		retired_poison = 7,   // folded into `earth` (poison and impact now share it - 4.73's recorded merge)
		retired_electric = 8, // folded into `lightning`
		retired_blood = 9,    // Bloody Shock Wave is Magic
		retired_shadow = 10,  // carried by no spell, ever
		retired_light = 11,   // carried by no spell, ever
		// A DELIVERY UNDER `physical`, and a leaf forever. A bow shot carries it (ranged_pass_aspects, HB-0375), so
		// Arrow Protection's row on it reaches every shot and nothing else - asserted by name in the self-test.
		arrow = 12,
		retired_energy = 13,  // 0111's "neutral"; every spell that carried it is Magic
		retired_burn = 14,    // folded into `fire`
		retired_ice = 15,     // 0111's sub-element under `water`; the element itself is now `ice` (4)
		// 16 `stone` and 17 `force` were reserved by 4.63 and are never reissued either, hence 20 next
		// --- APPENDED BY legacy world 0112 ---
		melee = 18,     // every swing in the game - world_runtime's three melee sites carry melee_pass_aspects()
		elemental = 19, // THE HIDDEN GROUP over the five elements (see the opening paragraph); never displayed
	};

	// damage_element shares these four codes, pinned at compile time since nothing at runtime could notice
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

	// The element an absorb item effect guards against (HB-0488); none for any other kind.
	[[nodiscard]] constexpr damage_type element_of_absorb_kind(item_effect kind)
	{
		switch (kind)
		{
		case item_effect::magic_absorb:
			return damage_type::magic;
		case item_effect::earth_absorb:
			return damage_type::earth;
		case item_effect::lightning_absorb:
			return damage_type::lightning;
		case item_effect::fire_absorb:
			return damage_type::fire;
		case item_effect::ice_absorb:
			return damage_type::ice;
		default:
			return damage_type::none;
		}
	}

	// An element's slot in all_elements (HB-0488's per-element absorb array); nullopt for a non-element type.
	[[nodiscard]] constexpr std::optional<std::size_t> element_slot_of(damage_type type)
	{
		for (std::size_t slot = 0; slot < all_elements.size(); ++slot)
		{
			if (all_elements[slot] == type)
			{
				return slot;
			}
		}
		return std::nullopt;
	}

	// IS THIS A CODE legacy world 0112 RETIRED? A row keyed on one matches nothing, and the loader says so.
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

	// HOW MANY TYPES ONE HIT MAY CARRY - a bound on the hit, not on the code space; every set built today holds two
	inline constexpr std::size_t max_pass_aspects = 8;

	// WHAT ONE HIT CARRIES: a fixed-capacity inline set (no allocation, and no ceiling on the code space as a
	// bitmask would impose). Order carries no meaning; membership is the only question.
	class aspect_set
	{
	public:
		constexpr aspect_set() = default;

		// TRUE when the type is present afterwards (adding twice is a no-op); FALSE means the set was FULL and the type
		// was dropped, which a loader must report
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

		// the union with add's semantics per member, which is the double-dip guard: a shared `elemental` counts once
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

		// the same members in any order - the only honest equality, used by the self-tests against the constants below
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

	// HOW FAR A PARENT WALK MAY GO: the seeded forest is one deep, so this bounds a cyclic row rather than tuning
	// anything; spell_service names any chain that reaches it at boot.
	inline constexpr int max_aspect_parent_depth = 4;

	// one declared type's chain must not fill a hit's set alone, or a second declared element would be dropped
	static_assert(max_aspect_parent_depth < static_cast<int>(max_pass_aspects),
	              "max_aspect_parent_depth must leave room in an aspect_set for a second declared type");

	// THE CLOSURE OF ONE DECLARED TYPE through parent_of (empty = not in the forest, 0 = a root). One bounded walk
	// shared by spell_service and cache_service; a missing code still carries itself.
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

	// IS THE 4.73b MODEL SEEDED? True when the hidden `elemental` group exists; below legacy world 0112 it does not.
	template <typename parent_lookup>
	[[nodiscard]] constexpr bool damage_model_seeded(const parent_lookup& parent_of)
	{
		return parent_of(static_cast<int>(damage_type::elemental)).has_value();
	}

	// the schema that seeds it, named for the boot error only; the data probe above is the gate
	inline constexpr int damage_model_world_schema = 112;

	// MAY A SPELL CARRY THIS? `elemental`, no `physical`, and one of the five elements - so the hidden group alone,
	// or a physical type, is refused at load (spells.md 4.73b).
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

	// THE MAGIC ELEMENT'S HIT, {magic, elemental}: a spell declaring no element, every spell below legacy world 0112,
	// and a periodic status tick. A code constant, since the fallback must exist when the data does not.
	[[nodiscard]] constexpr aspect_set magic_pass_aspects()
	{
		aspect_set carried;
		carried.add(damage_type::magic);
		carried.add(damage_type::elemental);
		return carried;
	}

	// A MELEE SWING'S HIT, {melee, physical}, at all three melee sites; the set matters, since Berserk keys on
	// `physical`. A code constant, pinned against the forest by the seeded self-test.
	[[nodiscard]] constexpr aspect_set melee_pass_aspects()
	{
		aspect_set carried;
		carried.add(damage_type::melee);
		carried.add(damage_type::physical);
		return carried;
	}

	// A BOW SHOT'S HIT, {arrow, physical} (HB-0375): `physical` is what Berserk keys on, `arrow` what Arrow Protection
	// does. A code constant, as melee_pass_aspects.
	[[nodiscard]] constexpr aspect_set ranged_pass_aspects()
	{
		aspect_set carried;
		carried.add(damage_type::arrow);
		carried.add(damage_type::physical);
		return carried;
	}

	// WHAT A HIT DISPLAYS AS: its element, Magic (0) when it carries no other. Several elements display the lowest
	// code (lossy, and warned about at boot).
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

	// WHAT IS WIRED (legacy world 0112): melee sites carry melee_pass_aspects(), a bow shot ranged_pass_aspects(),
	// spells their declared closure, status ticks magic_pass_aspects(); unreached: `melee` as a rule key, and a
	// weapon's second hit.

} // namespace hb::shared::game
