#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <stdexcept>

// DECLARED ATTACKS (HB-0405, plan creature_scripting sect. 6): what a creature can attack with, as data. An entity
// or behavior script declares a list (`attack_list attacks() const`); the framework chases to the farthest attack it
// can use now and, at each attack beat, uses the first one it can use whose reach holds the gap. A creature with no
// declaration has one swing, out to its template's attack reach. Modifiers do not declare; they change the pick in
// creature_before_attack.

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

	// One attack. A swing is usable whenever its reach holds; a spell also needs script_world::can_cast (mana and its
	// cooldown).
	struct attack_option
	{
		attack_kind kind = attack_kind::swing;
		std::int32_t spell_id = 0; // spell only
		reach_band reach;
		bool critical = false;        // swing only: it goes out as a critical, with the critical's flat bonus
		bool cast_with_swing = false; // spell only: a swing motion carries it, with no blow (HB-0401)
		int cooldown_ms = 0;          // spell only: the least time before this creature casts that spell again
	};

	// A declaration, in order of preference. Fixed capacity, so asking for it allocates nothing.
	class attack_list
	{
	public:
		static constexpr std::size_t capacity = 4;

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
