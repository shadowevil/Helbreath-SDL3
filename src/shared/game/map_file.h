#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hb::shared::game
{

	// Compiled map format "HBM1", little-endian (.claude/design/decisions/map-format.md): a header, a section table,
	// then planar per-tile sections (tile_id, attributes, provenance); unknown section ids are skipped with a warning.

	inline constexpr std::array<char, 4> map_magic = {'H', 'B', 'M', '1'};
	inline constexpr std::uint16_t map_format_version = 2; // v2: single tile_id plane
	inline constexpr std::size_t map_internal_name_size = 32; // <=31 chars + NUL padding
	inline constexpr std::size_t map_internal_name_max = 31;

	// Section table entry width on disk: id(2) + flags(2) + offset(4) + stored(4) + raw(4).
	inline constexpr std::size_t map_section_entry_size = 16;

	// Section ids.
	namespace map_section
	{
		enum id : std::uint16_t
		{
			tile_id = 1,
			attributes = 2,
			provenance = 3,
		};
	}

	// Section flag bits.
	namespace map_section_flags
	{
		enum bits : std::uint16_t
		{
			none = 0x0000,
			deflate = 0x0001, // section data is a zlib stream of raw_size bytes
		};
	}

	// Per-tile attribute flag bits, OUR named flags baked at conversion; the 1999 magic numbers die in the converter.
	namespace map_flags
	{
		enum bits : std::uint8_t
		{
			none = 0x00,
			blocked = 0x01,  // collision: nothing may stand here
			farm = 0x02,     // farmable ground
			water = 0x04,    // water tile (baked from the original floor-id water rule)
			nodamage = 0x08, // no combat damage on this tile (teleport/waypoint pads, shrine interiors). The
			                 // per-MAP damage_allowed flag (hb_world) covers whole buildings; this is per-tile.
			                 // Authored by the map compiler later; the runtime gate is in place now.
		};
	}

	// A fully loaded map: dimensions plus the tile_id and attribute planes. Out-of-bounds reads as blocked (the world
	// edge is a wall).
	struct map_data
	{
		std::string internal_name;
		int width = 0;
		int height = 0;
		std::uint64_t content_hash = 0;
		std::vector<std::uint16_t> tile_id;
		std::vector<std::uint8_t> attributes;

		// Width-stride indexing (NOT the original server's x + y*sizeY aliasing, quirk #1).
		[[nodiscard]] std::size_t index(int x, int y) const
		{
			return static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
		}

		[[nodiscard]] bool in_bounds(int x, int y) const
		{
			return x >= 0 && y >= 0 && x < width && y < height;
		}

		[[nodiscard]] bool is_blocked(int x, int y) const
		{
			if (!in_bounds(x, y))
				return true;
			return (attributes[index(x, y)] & map_flags::blocked) != 0;
		}

		[[nodiscard]] bool is_water(int x, int y) const
		{
			if (!in_bounds(x, y))
				return false;
			return (attributes[index(x, y)] & map_flags::water) != 0;
		}

		// A per-tile no-combat-damage pad: a swing whose attacker OR target tile is one deals zero damage (the animation
		// still plays). Out of bounds is not one.
		[[nodiscard]] bool is_nodamage(int x, int y) const
		{
			if (!in_bounds(x, y))
				return false;
			return (attributes[index(x, y)] & map_flags::nodamage) != 0;
		}

		// In-bounds and not blocked. Water is reported separately; spawn rules decide.
		[[nodiscard]] bool is_walkable(int x, int y) const
		{
			return in_bounds(x, y) && !is_blocked(x, y);
		}

		// The MOVEMENT walkability rule (in bounds, not blocked, not water - water passed in 1999), shared by the client's
		// pathfinding and the server's move validation.
		[[nodiscard]] bool is_passable(int x, int y) const
		{
			return in_bounds(x, y) && !is_blocked(x, y) && !is_water(x, y);
		}
	};

	// Lightweight header read for repository scans (no tile payload decompressed).
	struct map_header_info
	{
		std::string internal_name;
		int width = 0;
		int height = 0;
		std::uint64_t content_hash = 0;
	};

	// Reads and validates only the fixed header. Throws std::runtime_error on bad magic,
	// unsupported version, or truncation.
	[[nodiscard]] map_header_info read_map_header(const std::filesystem::path& path);

	// Loads, validates, and decompresses a .map into a map_data. Throws std::runtime_error
	// on any structural problem (magic/version/truncation/section size mismatch).
	[[nodiscard]] map_data load_map(const std::filesystem::path& path);

	// Stable FNV-1a 64-bit content hash over the raw plane bytes in section-id order (tile_id, attributes): the
	// header field. The world server recomputes it for every map it loads and refuses a mismatch.
	[[nodiscard]] std::uint64_t compute_map_content_hash(const std::vector<std::uint16_t>& tile_id,
	                                                     const std::vector<std::uint8_t>& attributes);

} // namespace hb::shared::game
