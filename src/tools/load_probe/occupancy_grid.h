#pragma once

#include "shared/util/claude_testing.h"

#include "shared/game/map_file.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#ifdef DEF_CLAUDE_TESTING

namespace hb::tools
{
	// How many bots the tool believes stand on each tile, shared by every worker without a lock. A step is only
	// sent after try_claim takes its destination from 0 to 1, so two bots can never be sent at one tile.
	class occupancy_grid
	{
	public:
		explicit occupancy_grid(const hb::shared::game::map_data& map)
			: m_map(map),
			  m_cells(static_cast<std::size_t>(map.width) * static_cast<std::size_t>(map.height))
		{
		}

		[[nodiscard]] const hb::shared::game::map_data& map() const
		{
			return m_map;
		}

		// Takes a passable, empty tile. False when the map blocks it or a bot holds it.
		bool try_claim(int x, int y)
		{
			if (!m_map.is_passable(x, y))
			{
				return false;
			}
			std::uint16_t expected = 0;
			return m_cells[m_map.index(x, y)].compare_exchange_strong(expected, 1);
		}

		void add(int x, int y)
		{
			if (m_map.in_bounds(x, y))
			{
				m_cells[m_map.index(x, y)].fetch_add(1);
			}
		}

		// Removes one bot from a tile, never below zero.
		void release(int x, int y)
		{
			if (!m_map.in_bounds(x, y))
			{
				return;
			}
			auto& cell = m_cells[m_map.index(x, y)];
			std::uint16_t current = cell.load();
			while (current != 0 && !cell.compare_exchange_weak(current, static_cast<std::uint16_t>(current - 1)))
			{
			}
		}

		[[nodiscard]] int count(int x, int y) const
		{
			return m_map.in_bounds(x, y) ? static_cast<int>(m_cells[m_map.index(x, y)].load()) : 0;
		}

	private:
		const hb::shared::game::map_data& m_map;
		std::vector<std::atomic<std::uint16_t>> m_cells;
	};
} // namespace hb::tools

#endif // DEF_CLAUDE_TESTING
