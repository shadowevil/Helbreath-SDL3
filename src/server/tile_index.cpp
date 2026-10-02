#include "tile_index.h"

namespace hb::server
{

	void tile_index::add_map(std::int64_t map_id, int width, int height)
	{
		map_cells& cells = m_maps[map_id];
		if (!cells.cells.empty())
		{
			return; // already known: its occupants stay where they are listed
		}
		const int cell_tiles = 1 << cell_shift;
		cells.columns = std::max(1, (width + cell_tiles - 1) >> cell_shift);
		cells.rows = std::max(1, (height + cell_tiles - 1) >> cell_shift);
		cells.cells.resize(static_cast<std::size_t>(cells.columns) * static_cast<std::size_t>(cells.rows));
	}

	const tile_index::map_cells* tile_index::cells_of(std::int64_t map_id) const
	{
		const auto found = m_maps.find(map_id);
		return found != m_maps.end() ? &found->second : nullptr;
	}

	tile_index::map_cells& tile_index::cells_for(std::int64_t map_id)
	{
		const auto found = m_maps.find(map_id);
		if (found != m_maps.end())
		{
			return found->second;
		}
		add_map(map_id, 0, 0);
		return m_maps[map_id];
	}

	void tile_index::unlist(slot& held, std::uint32_t id)
	{
		if (!held.listed)
		{
			return;
		}
		std::vector<occupant>& cell = cells_for(held.map_id).cell_at(held.x, held.y);
		const auto found = std::find_if(cell.begin(), cell.end(),
		                                [id](const occupant& listed) { return listed.id == id; });
		if (found != cell.end())
		{
			// Order inside a cell means nothing (a tie is settled by `order`), so the last entry fills the gap.
			*found = cell.back();
			cell.pop_back();
			--m_listed;
		}
		held.listed = false;
	}

	void tile_index::sync(slot& held, bool present, const occupant& now_at, std::int64_t map_id)
	{
		if (held.listed && present && held.map_id == map_id && held.x == now_at.x && held.y == now_at.y)
		{
			return; // already listed exactly there
		}
		unlist(held, now_at.id);
		if (!present)
		{
			return;
		}
		cells_for(map_id).cell_at(now_at.x, now_at.y).push_back(now_at);
		++m_listed;
		held.listed = true;
		held.map_id = map_id;
		held.x = now_at.x;
		held.y = now_at.y;
	}

	bool tile_index::occupied(std::int64_t map_id, int x, int y, std::uint32_t exclude_id) const
	{
		const map_cells* cells = cells_of(map_id);
		if (cells == nullptr)
		{
			return false;
		}
		for (const occupant& listed : cells->cell(cells->column_of(x), cells->row_of(y)))
		{
			if (listed.x == x && listed.y == y && listed.id != exclude_id)
			{
				return true;
			}
		}
		return false;
	}

	bool tile_index::holds(std::int64_t map_id, int x, int y, std::uint32_t id) const
	{
		const map_cells* cells = cells_of(map_id);
		if (cells == nullptr)
		{
			return false;
		}
		for (const occupant& listed : cells->cell(cells->column_of(x), cells->row_of(y)))
		{
			if (listed.x == x && listed.y == y && listed.id == id)
			{
				return true;
			}
		}
		return false;
	}

	bool tile_index::any_within(std::int64_t map_id, int x, int y, int radius, occupant_kind kind) const
	{
		const map_cells* cells = cells_of(map_id);
		if (cells == nullptr || radius < 0)
		{
			return false;
		}
		const int first_column = cells->column_of(x - radius);
		const int last_column = cells->column_of(x + radius);
		const int last_row = cells->row_of(y + radius);
		for (int row = cells->row_of(y - radius); row <= last_row; ++row)
		{
			for (int column = first_column; column <= last_column; ++column)
			{
				for (const occupant& listed : cells->cell(column, row))
				{
					const int distance = std::max(listed.x > x ? listed.x - x : x - listed.x,
					                              listed.y > y ? listed.y - y : y - listed.y);
					if (listed.kind == kind && distance <= radius)
					{
						return true;
					}
				}
			}
		}
		return false;
	}

} // namespace hb::server
