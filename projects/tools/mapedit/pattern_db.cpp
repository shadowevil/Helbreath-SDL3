#include "pattern_db.h"

#include "amd_map.h"

#include "shared/util/log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <unordered_set>

namespace hb::tools::mapedit
{

namespace
{

// a tile is treated as inherently blocked when the originals mark it so this often
constexpr double blocked_probability_threshold = 0.5;

} // namespace

void pattern_db::mine(const std::filesystem::path& mapdata_directory)
{
	const std::uint64_t start_ticks = SDL_GetTicks();

	std::unordered_map<std::uint64_t, std::uint32_t> east_pairs;
	std::unordered_map<std::uint64_t, std::uint32_t> south_pairs;
	std::unordered_map<std::uint64_t, std::uint32_t> block_east_pairs;
	std::unordered_map<std::uint64_t, std::uint32_t> block_south_pairs;
	std::uint64_t samples = 0;

	for (const amd_entry& entry : scan_mapdata(mapdata_directory))
	{
		amd_map map;
		try
		{
			map = load_amd(entry.path);
		}
		catch (const std::exception& error)
		{
			log::warning("pattern mine skipping {}: {}", entry.name, error.what());
			continue;
		}

		const auto tile_index = [this](std::uint16_t id, std::uint16_t frame)
		{
			const tile_key key = (static_cast<tile_key>(id) << 16) | frame;
			const auto existing = m_index.find(key);
			if (existing != m_index.end()) return existing->second;
			const auto index = static_cast<std::uint32_t>(m_keys.size());
			m_index.emplace(key, index);
			m_keys.push_back(key);
			m_counts.push_back(0);
			m_blocked_counts.push_back(0);
			return index;
		};

		for (int y = 0; y < map.height; ++y)
		{
			for (int x = 0; x < map.width; ++x)
			{
				const std::size_t i = map.index(x, y);
				const std::uint32_t here = tile_index(map.floor_id[i], map.floor_frame[i]);
				m_counts[here]++;
				if ((map.attributes[i] & tile_attribute::blocked) != 0) m_blocked_counts[here]++;

				if (x + 1 < map.width)
				{
					const std::size_t r = map.index(x + 1, y);
					const std::uint32_t right = tile_index(map.floor_id[r], map.floor_frame[r]);
					east_pairs[(static_cast<std::uint64_t>(here) << 32) | right]++;
					++samples;
				}
				if (y + 1 < map.height)
				{
					const std::size_t d = map.index(x, y + 1);
					const std::uint32_t below = tile_index(map.floor_id[d], map.floor_frame[d]);
					south_pairs[(static_cast<std::uint64_t>(here) << 32) | below]++;
					++samples;
				}
			}
		}

		// block lattice pass (full 3x2 blocks only; ragged map edges are excluded)
		const int blocks_x = map.width / block_width_tiles;
		const int blocks_y = map.height / block_height_tiles;
		std::vector<std::uint32_t> block_grid(static_cast<std::size_t>(blocks_x) * blocks_y);
		for (int by = 0; by < blocks_y; ++by)
		{
			for (int bx = 0; bx < blocks_x; ++bx)
			{
				block_value value;
				for (int cell = 0; cell < 6; ++cell)
				{
					const int tx = bx * block_width_tiles + cell % block_width_tiles;
					const int ty = by * block_height_tiles + cell / block_width_tiles;
					const std::size_t i = map.index(tx, ty);
					value[static_cast<std::size_t>(cell)] =
						(static_cast<tile_key>(map.floor_id[i]) << 16) | map.floor_frame[i];
				}
				auto it = m_block_index.find(value);
				if (it == m_block_index.end())
				{
					it = m_block_index.emplace(value, static_cast<std::uint32_t>(m_block_values.size())).first;
					m_block_values.push_back(value);
					m_block_counts.push_back(0);
				}
				m_block_counts[it->second]++;
				block_grid[static_cast<std::size_t>(by) * blocks_x + bx] = it->second;
			}
		}
		for (int by = 0; by < blocks_y; ++by)
		{
			for (int bx = 0; bx < blocks_x; ++bx)
			{
				const std::uint32_t here = block_grid[static_cast<std::size_t>(by) * blocks_x + bx];
				if (bx + 1 < blocks_x)
				{
					const std::uint32_t right = block_grid[static_cast<std::size_t>(by) * blocks_x + bx + 1];
					block_east_pairs[(static_cast<std::uint64_t>(here) << 32) | right]++;
				}
				if (by + 1 < blocks_y)
				{
					const std::uint32_t below = block_grid[(static_cast<std::size_t>(by) + 1) * blocks_x + bx];
					block_south_pairs[(static_cast<std::uint64_t>(here) << 32) | below]++;
				}
				if (bx + 1 < blocks_x && by + 1 < blocks_y)
				{
					// block indices stay well under 16 bits (~12.3k vocabulary)
					const std::uint64_t quad =
						(static_cast<std::uint64_t>(here) << 48) |
						(static_cast<std::uint64_t>(block_grid[static_cast<std::size_t>(by) * blocks_x + bx + 1]) << 32) |
						(static_cast<std::uint64_t>(block_grid[(static_cast<std::size_t>(by) + 1) * blocks_x + bx]) << 16) |
						block_grid[(static_cast<std::size_t>(by) + 1) * blocks_x + bx + 1];
					m_quad_counts[quad]++;
				}
			}
		}
	}

	m_east.resize(m_keys.size());
	m_west.resize(m_keys.size());
	m_south.resize(m_keys.size());
	m_north.resize(m_keys.size());
	for (const auto& [key, count] : east_pairs)
	{
		const auto a = static_cast<std::uint32_t>(key >> 32);
		const auto b = static_cast<std::uint32_t>(key & 0xffffffff);
		m_east[a].push_back({b, count});
		m_west[b].push_back({a, count});
	}
	for (const auto& [key, count] : south_pairs)
	{
		const auto a = static_cast<std::uint32_t>(key >> 32);
		const auto b = static_cast<std::uint32_t>(key & 0xffffffff);
		m_south[a].push_back({b, count});
		m_north[b].push_back({a, count});
	}

	// sorted neighbor lists make the allowed-pair checks a binary search
	const auto by_tile = [](const neighbor& a, const neighbor& b) { return a.tile < b.tile; };
	for (auto* table : {&m_east, &m_west, &m_south, &m_north})
	{
		for (auto& list : *table) std::ranges::sort(list, by_tile);
	}

	// block adjacency tables
	m_block_east.resize(m_block_values.size());
	m_block_west.resize(m_block_values.size());
	m_block_south.resize(m_block_values.size());
	m_block_north.resize(m_block_values.size());
	for (const auto& [key, count] : block_east_pairs)
	{
		const auto a = static_cast<std::uint32_t>(key >> 32);
		const auto b = static_cast<std::uint32_t>(key & 0xffffffff);
		m_block_east[a].push_back({b, count});
		m_block_west[b].push_back({a, count});
	}
	for (const auto& [key, count] : block_south_pairs)
	{
		const auto a = static_cast<std::uint32_t>(key >> 32);
		const auto b = static_cast<std::uint32_t>(key & 0xffffffff);
		m_block_south[a].push_back({b, count});
		m_block_north[b].push_back({a, count});
	}
	for (auto* table : {&m_block_east, &m_block_west, &m_block_south, &m_block_north})
	{
		for (auto& list : *table) std::ranges::sort(list, by_tile);
	}

	// pure single-id blocks per floor id (block-level bucket fill domain)
	for (std::uint32_t index = 0; index < m_block_values.size(); ++index)
	{
		const block_value& value = m_block_values[index];
		const auto id = static_cast<std::uint16_t>(value[0] >> 16);
		bool pure = true;
		for (const tile_key key : value)
		{
			if (static_cast<std::uint16_t>(key >> 16) != id) pure = false;
		}
		if (pure) m_blocks_by_id[id].push_back(index);
	}

	// id-level groupings: tiles per floor id, and the id adjacency graph
	std::unordered_map<std::uint16_t, std::unordered_set<std::uint16_t>> id_graph;
	for (std::uint32_t index = 0; index < m_keys.size(); ++index)
	{
		m_tiles_by_id[static_cast<std::uint16_t>(m_keys[index] >> 16)].push_back(index);
	}
	const auto link_ids = [this, &id_graph](const std::unordered_map<std::uint64_t, std::uint32_t>& pairs)
	{
		for (const auto& [key, count] : pairs)
		{
			const auto a = static_cast<std::uint16_t>(m_keys[static_cast<std::uint32_t>(key >> 32)] >> 16);
			const auto b = static_cast<std::uint16_t>(m_keys[static_cast<std::uint32_t>(key & 0xffffffff)] >> 16);
			if (a == b) continue;
			id_graph[a].insert(b);
			id_graph[b].insert(a);
		}
	};
	link_ids(east_pairs);
	link_ids(south_pairs);
	for (const auto& [id, neighbors] : id_graph)
	{
		m_id_neighbors[id].assign(neighbors.begin(), neighbors.end());
	}

	m_ready.store(true, std::memory_order_release);
	log::info("pattern mine: {} tiles ({} east / {} south rules), {} blocks ({} east / {} south rules), {} samples in {} ms",
	          m_keys.size(), east_pairs.size(), south_pairs.size(),
	          m_block_values.size(), block_east_pairs.size(), block_south_pairs.size(),
	          samples, SDL_GetTicks() - start_ticks);
}

std::uint32_t pattern_db::index_of(tile_key key) const
{
	const auto it = m_index.find(key);
	return (it != m_index.end()) ? it->second : no_tile;
}

bool pattern_db::usually_blocked(std::uint32_t index) const
{
	return m_blocked_counts[index] >
	       static_cast<std::uint32_t>(m_counts[index] * blocked_probability_threshold);
}

namespace
{

bool list_contains(const std::vector<pattern_db::neighbor>& list, std::uint32_t tile)
{
	const auto it = std::ranges::lower_bound(list, tile, {}, &pattern_db::neighbor::tile);
	return it != list.end() && it->tile == tile;
}

} // namespace

bool pattern_db::east_allowed(std::uint32_t left, std::uint32_t right) const
{
	return list_contains(m_east[left], right);
}

bool pattern_db::south_allowed(std::uint32_t top, std::uint32_t bottom) const
{
	return list_contains(m_south[top], bottom);
}

const std::vector<std::uint32_t>& pattern_db::family_of(std::uint16_t floor_id) const
{
	static const std::vector<std::uint32_t> empty;
	const auto it = m_tiles_by_id.find(floor_id);
	return (it != m_tiles_by_id.end()) ? it->second : empty;
}

const std::vector<std::uint16_t>& pattern_db::id_neighbors(std::uint16_t floor_id) const
{
	static const std::vector<std::uint16_t> empty;
	const auto it = m_id_neighbors.find(floor_id);
	return (it != m_id_neighbors.end()) ? it->second : empty;
}

std::uint32_t pattern_db::block_index_of(const block_value& value) const
{
	const auto it = m_block_index.find(value);
	return (it != m_block_index.end()) ? it->second : no_block;
}

const std::vector<std::uint32_t>& pattern_db::block_family_of(std::uint16_t floor_id) const
{
	static const std::vector<std::uint32_t> empty;
	const auto it = m_blocks_by_id.find(floor_id);
	return (it != m_blocks_by_id.end()) ? it->second : empty;
}

std::uint32_t pattern_db::quad_count(std::uint32_t upper_left, std::uint32_t upper_right,
                                     std::uint32_t lower_left, std::uint32_t lower_right) const
{
	const std::uint64_t quad = (static_cast<std::uint64_t>(upper_left) << 48) |
	                           (static_cast<std::uint64_t>(upper_right) << 32) |
	                           (static_cast<std::uint64_t>(lower_left) << 16) | lower_right;
	const auto it = m_quad_counts.find(quad);
	return (it != m_quad_counts.end()) ? it->second : 0;
}

} // namespace hb::tools::mapedit
