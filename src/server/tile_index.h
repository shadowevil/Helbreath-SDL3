#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// WHO STANDS WHERE (HB-0266): every entered, living player and every live creature, per map, bucketed into
	// square cells, so "is this tile taken" and "who is nearest" read the few cells around a tile instead of
	// every player and every creature on the map. It holds ids and tiles only; the world runtime owns the
	// entities and calls sync() wherever one's tile, map or presence changes.
	class tile_index
	{
	public:
		enum class occupant_kind : std::uint8_t
		{
			player,
			creature,
		};

		// Where an entity is listed now. Kept by the entity's owner (the session, the npc) and written only by
		// sync(), so an unlisting never depends on where the entity has since been moved to.
		struct slot
		{
			bool listed = false;
			std::int64_t map_id = 0;
			int x = 0;
			int y = 0;
		};

		struct occupant
		{
			std::uint32_t id = 0;
			// The entity's place in the scan this index replaced (a player's accept order, a creature's roster
			// order): the lower one wins a distance tie, so a lookup answers exactly as that scan did.
			std::uint64_t order = 0;
			int x = 0;
			int y = 0;
			occupant_kind kind = occupant_kind::player;
		};

		// A map's size in tiles; a map never added still works, as one cell.
		void add_map(std::int64_t map_id, int width, int height);
		// Lists, moves or unlists one entity so the index says what `present`, the map and the tile say now.
		void sync(slot& held, bool present, const occupant& now_at, std::int64_t map_id);
		// Is the tile held by anything other than `exclude_id`?
		[[nodiscard]] bool occupied(std::int64_t map_id, int x, int y, std::uint32_t exclude_id) const;
		// Is this entity listed on exactly this tile? (the consistency check)
		[[nodiscard]] bool holds(std::int64_t map_id, int x, int y, std::uint32_t id) const;
		[[nodiscard]] std::size_t size() const
		{
			return m_listed;
		}
		// Is any occupant of `kind` within `radius` tiles (Chebyshev) of the tile? Stops at the first.
		[[nodiscard]] bool any_within(std::int64_t map_id, int x, int y, int radius, occupant_kind kind) const;

		// The nearest occupant of `kind` (nullopt = either kind) within `radius` tiles (Chebyshev) of the tile that
		// `accept` takes; the lower `order` wins a tie.
		template <typename predicate>
		[[nodiscard]] std::optional<occupant> nearest(std::int64_t map_id, int x, int y, int radius,
		                                              std::optional<occupant_kind> kind, const predicate& accept) const
		{
			std::optional<occupant> best;
			int best_distance = radius + 1;
			const map_cells* cells = cells_of(map_id);
			if (cells == nullptr || radius < 0)
			{
				return best;
			}
			const int first_column = cells->column_of(x - radius);
			const int last_column = cells->column_of(x + radius);
			const int first_row = cells->row_of(y - radius);
			const int last_row = cells->row_of(y + radius);
			for (int row = first_row; row <= last_row; ++row)
			{
				for (int column = first_column; column <= last_column; ++column)
				{
					for (const occupant& candidate : cells->cell(column, row))
					{
						if (kind.has_value() && candidate.kind != *kind)
						{
							continue;
						}
						const int distance = std::max(candidate.x > x ? candidate.x - x : x - candidate.x,
						                              candidate.y > y ? candidate.y - y : y - candidate.y);
						const bool nearer = distance < best_distance ||
						                    (distance == best_distance && best.has_value() &&
						                     candidate.order < best->order);
						if (distance <= radius && nearer && accept(candidate))
						{
							best_distance = distance;
							best = candidate;
						}
					}
				}
			}
			return best;
		}

		// Calls `visit` with every occupant of `kind` within `radius` tiles (Chebyshev) of the tile, in no order.
		template <typename visitor>
		void for_each_within(std::int64_t map_id, int x, int y, int radius, occupant_kind kind, const visitor& visit) const
		{
			const map_cells* cells = cells_of(map_id);
			if (cells == nullptr || radius < 0)
			{
				return;
			}
			for (int row = cells->row_of(y - radius); row <= cells->row_of(y + radius); ++row)
			{
				for (int column = cells->column_of(x - radius); column <= cells->column_of(x + radius); ++column)
				{
					for (const occupant& candidate : cells->cell(column, row))
					{
						const int dx = candidate.x > x ? candidate.x - x : x - candidate.x;
						const int dy = candidate.y > y ? candidate.y - y : y - candidate.y;
						if (candidate.kind == kind && std::max(dx, dy) <= radius)
						{
							visit(candidate);
						}
					}
				}
			}
		}

	private:
		// Tiles per cell side, as a shift: 8 x 8 tiles, so an aggro radius reads a handful of cells.
		static constexpr int cell_shift = 3;

		struct map_cells
		{
			int columns = 1;
			int rows = 1;
			std::vector<std::vector<occupant>> cells; // rows x columns, row-major

			// A tile outside the map lands in the nearest edge cell: listed and found by the same rule.
			[[nodiscard]] int column_of(int x) const
			{
				return std::clamp(x >> cell_shift, 0, columns - 1);
			}
			[[nodiscard]] int row_of(int y) const
			{
				return std::clamp(y >> cell_shift, 0, rows - 1);
			}
			[[nodiscard]] const std::vector<occupant>& cell(int column, int row) const
			{
				return cells[static_cast<std::size_t>(row) * static_cast<std::size_t>(columns) +
				             static_cast<std::size_t>(column)];
			}
			[[nodiscard]] std::vector<occupant>& cell_at(int x, int y)
			{
				return cells[static_cast<std::size_t>(row_of(y)) * static_cast<std::size_t>(columns) +
				             static_cast<std::size_t>(column_of(x))];
			}
		};

		[[nodiscard]] const map_cells* cells_of(std::int64_t map_id) const;
		[[nodiscard]] map_cells& cells_for(std::int64_t map_id);
		void unlist(slot& held, std::uint32_t id);

		std::unordered_map<std::int64_t, map_cells> m_maps;
		std::size_t m_listed = 0;
	};

} // namespace hb::server
