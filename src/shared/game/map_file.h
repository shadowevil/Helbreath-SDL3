#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hb::shared::game
{

	// Compiled map format "HBM1" (.claude/design/decisions.md, "map data & .map format"). Produced
	// offline by assetc from the original .amd, consumed at runtime by this one shared
	// reader (the server validates spawn positions against it; the client map renderer will
	// later draw from it). Little-endian throughout.
	//
	// Layout:
	//   [header]        magic "HBM1", format version, flags, internal name (32 bytes),
	//                   width/height (u16), content hash (u64), section count (u16)
	//   [section table] section_count x { id u16, flags u16, offset u32, stored u32, raw u32 }
	//   [section data]  each section's bytes at its offset (deflate-compressed when its
	//                   compression flag is set)
	//
	// Planar sections (structure-of-arrays, one value per tile, row-major, x fastest):
	//   tile_id (u16), attributes (u8 flag bits), provenance (JSON text).
	// The tile_id is a stable id from the tile registry (see tile_registry.h); it replaces the
	// original (floor_id, floor_frame) pair - one value per tile, lossless via the registry,
	// and the handle into the GPU tile atlas. No object plane, no teleport flag - those are
	// split into server-owned sidecars at conversion time. Unknown section ids are skipped
	// with a warning (forward compatible).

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

	// Per-tile attribute flag bits in the compiled map. These are OUR named flags, baked at
	// conversion time from the original .amd attribute byte plus the floor-id water rule -
	// the 1999 magic numbers (0x80 blocked, floor_id==19 water) die in the converter.
	namespace map_flags
	{
		enum bits : std::uint8_t
		{
			none = 0x00,
			blocked = 0x01,  // collision: nothing may stand here
			farm = 0x02,     // farmable ground
			water = 0x04,    // water tile (baked from the original floor-id water rule)
			nodamage = 0x08, // no combat damage on this tile (teleport/waypoint pads, shrine interiors). The
			                 // per-MAP damage_allowed flag (world.db) covers whole buildings; this is per-tile.
			                 // Authored by the map compiler later; the runtime gate is in place now.
		};
	}

	// A fully loaded map: dimensions plus the two runtime planes. tile_id indexes the tile
	// registry (0 = no tile); attributes carries the map_flags bits. Out-of-bounds queries
	// report blocked (the world edge is a wall).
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

		// A per-tile no-combat-damage pad (teleport/waypoint pads, shrine interiors). Out-of-bounds is not a
		// no-damage tile (it is simply blocked). Combat resolution treats a swing whose attacker OR target tile
		// is no-damage as a zero-damage swing (the animation still plays).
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

		// The MOVEMENT walkability rule: in-bounds AND not blocked AND not water. Our deviation from the
		// 1999 model (which let water pass). Used identically by the client pathfinder/prediction and the
		// server's move validation so reachability can never disagree between the two.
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

	// Stable 64-bit content hash over the raw (uncompressed) plane bytes, in section-id
	// order: tile_id, attributes. Used for the header field and for cache verification at
	// game-server join. FNV-1a, deterministic across platforms.
	[[nodiscard]] std::uint64_t compute_map_content_hash(const std::vector<std::uint16_t>& tile_id,
	                                                     const std::vector<std::uint8_t>& attributes);

} // namespace hb::shared::game
