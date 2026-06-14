#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hb::tools::mapedit
{

// The mined tile grammar of the original maps: every (floor id, frame) in use, how
// often it occurs, how often it is blocked, and which tiles legally sit next to it in
// each direction (with observed frequencies). This is the entire knowledge base the
// seam solver and bucket fill draw from - they can only produce tile pairings that
// exist somewhere in the 1999 data. Objects are deliberately out of scope (user
// directive): tiles first.
class pattern_db
{
public:
	using tile_key = std::uint32_t; // (floor_id << 16) | frame
	static constexpr std::uint32_t no_tile = 0xffffffff;

	struct neighbor
	{
		std::uint32_t tile = 0; // dense tile index
		std::uint32_t count = 0;
	};

	// Loads every .amd in the directory and builds the tables. Blocking; call from a
	// worker thread (or directly under autotest). Safe to use once ready() is true.
	void mine(const std::filesystem::path& mapdata_directory);

	bool ready() const { return m_ready.load(std::memory_order_acquire); }

	std::size_t vocabulary_size() const { return m_keys.size(); }
	std::uint32_t index_of(tile_key key) const;
	tile_key key_of(std::uint32_t index) const { return m_keys[index]; }
	std::uint32_t count_of(std::uint32_t index) const { return m_counts[index]; }
	bool usually_blocked(std::uint32_t index) const;

	// Observed neighbors of a tile in each direction, with frequencies.
	const std::vector<neighbor>& east_of(std::uint32_t index) const { return m_east[index]; }
	const std::vector<neighbor>& west_of(std::uint32_t index) const { return m_west[index]; }
	const std::vector<neighbor>& south_of(std::uint32_t index) const { return m_south[index]; }
	const std::vector<neighbor>& north_of(std::uint32_t index) const { return m_north[index]; }

	// True when (left east-of right) / (top south-of bottom) was ever observed.
	bool east_allowed(std::uint32_t left, std::uint32_t right) const;
	bool south_allowed(std::uint32_t top, std::uint32_t bottom) const;

	// All frames mined for one floor id, as dense indices (bucket fill domain).
	const std::vector<std::uint32_t>& family_of(std::uint16_t floor_id) const;

	// Floor ids ever observed adjacent to this id (the 931-pair id-level graph).
	const std::vector<std::uint16_t>& id_neighbors(std::uint16_t floor_id) const;

	// ------------------------------------------------------------------ blocks
	// The ground art is painted in 3x2-tile composite blocks; the block lattice is
	// the semantic unit the seam solver works on. A block value is its 6 tile keys,
	// row-major (top row then bottom row).
	using block_value = std::array<tile_key, 6>;
	static constexpr std::uint32_t no_block = 0xffffffff;

	std::size_t block_vocabulary_size() const { return m_block_values.size(); }
	std::uint32_t block_index_of(const block_value& value) const;
	const block_value& block_tiles(std::uint32_t index) const { return m_block_values[index]; }
	std::uint32_t block_count_of(std::uint32_t index) const { return m_block_counts[index]; }
	const std::vector<neighbor>& block_east_of(std::uint32_t index) const { return m_block_east[index]; }
	const std::vector<neighbor>& block_west_of(std::uint32_t index) const { return m_block_west[index]; }
	const std::vector<neighbor>& block_south_of(std::uint32_t index) const { return m_block_south[index]; }
	const std::vector<neighbor>& block_north_of(std::uint32_t index) const { return m_block_north[index]; }

	// All blocks made purely of one floor id (bucket fill domain at block level).
	const std::vector<std::uint32_t>& block_family_of(std::uint16_t floor_id) const;

	// 2x2 block patterns (6x4 tiles of context): the medium-range structure store -
	// shore gradients, cliff runs, paths and ridges live at this scale. Corners are
	// block indices: upper-left, upper-right, lower-left, lower-right.
	std::uint32_t quad_count(std::uint32_t upper_left, std::uint32_t upper_right,
	                         std::uint32_t lower_left, std::uint32_t lower_right) const;
	std::size_t quad_vocabulary_size() const { return m_quad_counts.size(); }

private:
	struct block_value_hash
	{
		std::size_t operator()(const block_value& value) const
		{
			std::uint64_t hash = 0xcbf29ce484222325ull;
			for (const tile_key key : value)
			{
				hash ^= key;
				hash *= 0x100000001b3ull;
			}
			return static_cast<std::size_t>(hash);
		}
	};

	std::unordered_map<tile_key, std::uint32_t> m_index;
	std::vector<tile_key> m_keys;
	std::vector<std::uint32_t> m_counts;
	std::vector<std::uint32_t> m_blocked_counts;
	std::vector<std::vector<neighbor>> m_east, m_west, m_south, m_north;
	std::unordered_map<std::uint16_t, std::vector<std::uint32_t>> m_tiles_by_id;
	std::unordered_map<std::uint16_t, std::vector<std::uint16_t>> m_id_neighbors;

	std::unordered_map<block_value, std::uint32_t, block_value_hash> m_block_index;
	std::vector<block_value> m_block_values;
	std::vector<std::uint32_t> m_block_counts;
	std::vector<std::vector<neighbor>> m_block_east, m_block_west, m_block_south, m_block_north;
	std::unordered_map<std::uint16_t, std::vector<std::uint32_t>> m_blocks_by_id;
	std::unordered_map<std::uint64_t, std::uint32_t> m_quad_counts; // 4x16-bit block indices

	std::atomic<bool> m_ready{false};
};

} // namespace hb::tools::mapedit
