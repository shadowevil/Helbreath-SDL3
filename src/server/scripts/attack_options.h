#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <stdexcept>

// DECLARED ATTACKS (HB-0405, plan creature_scripting sect. 6): what a creature can attack with, as data. An entity
// or behavior script declares a list (`attack_list attacks() const`); the framework chases to the farthest attack it
// can use now and, at each attack beat, picks one whose reach holds the gap (HB-0413, the cast-first rule): a usable
// spell is rolled first, each by its own chance_percent of all attacks; on a miss one of the swings holding the gap is
// picked evenly; none holding it, no attack and the chase closes in. A creature with no declaration has one swing,
// out to its template's attack reach. Modifiers do not declare; they change the pick in creature_before_attack.

namespace hb::server::scripts
{

	enum class attack_kind : std::uint8_t
	{
		swing,
		spell,
	};

	// The gaps an attack holds, in tiles, both ends included. A gap of 0 (a shared tile) counts as adjacent.
	struct reach_band
	{
		static constexpr int adjacent_tiles = 1;

		int min_tiles = adjacent_tiles;
		int max_tiles = adjacent_tiles;

		[[nodiscard]] constexpr bool holds(int gap_tiles) const
		{
			const int gap = gap_tiles < adjacent_tiles ? adjacent_tiles : gap_tiles;
			return gap >= min_tiles && gap <= max_tiles;
		}
	};

	// Where a spell lands relative to its target, on the line from the caster through the target (HB-0413).
	enum class aim_past_mode : std::uint8_t
	{
		at_target,  // on the target's tile
		exactly,    // `aim_past_tiles` tiles past the target
		up_to,      // a random 0..`aim_past_tiles` tiles past the target
	};

	// One attack. A swing is usable whenever its reach holds; a spell also needs script_world::can_cast (mana and its
	// cooldown).
	struct attack_option
	{
		static constexpr int certain_percent = 100;

		attack_kind kind = attack_kind::swing;
		std::int32_t spell_id = 0; // spell only
		reach_band reach;
		bool critical = false;        // swing only: it goes out as a critical (the look and the reach)
		bool critical_bonus = true;   // swing only: a critical also adds the flat critical bonus to its damage
		bool cast_with_swing = false; // spell only: a swing motion carries it, with no blow (HB-0401)
		int cooldown_ms = 0;          // spell only: the least time before this creature casts that spell again
		int chance_percent = certain_percent; // spell only: its share of all attacks when it is usable at the gap
		aim_past_mode aim = aim_past_mode::at_target; // spell only: where it lands past the target
		int aim_past_tiles = 0;                       // spell only: the tiles `aim` counts
	};

	// A declaration, in order of preference. Fixed capacity, so asking for it allocates nothing.
	class attack_list
	{
	public:
		static constexpr std::size_t capacity = 6;

		attack_list() = default;
		// A list past `capacity` throws: a script fault, which disables the script with one message.
		attack_list(std::initializer_list<attack_option> options)
		{
			for (const attack_option& option : options)
			{
				add(option);
			}
		}

		void add(const attack_option& option)
		{
			if (m_count >= capacity)
			{
				throw std::length_error("a creature declares at most attack_list::capacity attacks");
			}
			m_options[m_count] = option;
			++m_count;
		}

		[[nodiscard]] std::span<const attack_option> options() const { return {m_options.data(), m_count}; }
		[[nodiscard]] bool empty() const { return m_count == 0; }

	private:
		std::array<attack_option, capacity> m_options{};
		std::size_t m_count = 0;
	};

} // namespace hb::server::scripts
