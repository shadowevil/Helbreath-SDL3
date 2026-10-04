#pragma once

#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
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

	// fixed header: magic, version u16, flags u16, name, width u16, height u16, content_hash u64, section_count u16
	inline constexpr std::size_t map_header_fixed_size = sizeof(map_magic) + sizeof(std::uint16_t) + sizeof(std::uint16_t) +
	                                                     map_internal_name_size + sizeof(std::uint16_t) + sizeof(std::uint16_t) +
	                                                     sizeof(std::uint64_t) + sizeof(std::uint16_t);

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
			object_blocked = 0x10, // RUNTIME ONLY, never in a file: a placed object's footprint stands here (HB-0321).
			                       // Set and cleared through object_footprint.h, which keeps the per-tile count.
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
		// RUNTIME ONLY: how many placed objects block each tile (object_footprint.h). Empty until the first footprint
		// is applied, so a map no object blocks costs nothing.
		std::vector<std::uint8_t> object_block_counts;

		// Width-stride indexing (NOT the original server's x + y*sizeY aliasing, quirk #1).
		[[nodiscard]] std::size_t index(int x, int y) const
		{
			return static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
		}

		[[nodiscard]] bool in_bounds(int x, int y) const
		{
			return x >= 0 && y >= 0 && x < width && y < height;
		}

		// Terrain OR a placed object's footprint: every walkability caller sees both.
		[[nodiscard]] bool is_blocked(int x, int y) const
		{
			if (!in_bounds(x, y))
				return true;
			return (attributes[index(x, y)] & (map_flags::blocked | map_flags::object_blocked)) != 0;
		}

		// Only a placed object's footprint (the runtime bit); out of bounds is not one.
		[[nodiscard]] bool is_object_blocked(int x, int y) const
		{
			if (!in_bounds(x, y))
			{
				return false;
			}
			return (attributes[index(x, y)] & map_flags::object_blocked) != 0;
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

	// Bounds-checked little-endian cursor over an immutable byte buffer. Every read is
	// range-validated, so a truncated or corrupt file throws rather than reading OOB.
	class map_byte_reader
	{
	public:
		map_byte_reader(std::span<const std::uint8_t> data, std::string description)
			: m_data(data), m_description(std::move(description))
		{
		}

		void seek(std::size_t offset)
		{
			require(offset <= m_data.size(), "seek past end of file");
			m_position = offset;
		}

		template <typename T>
		[[nodiscard]] T read_le()
		{
			require(m_position + sizeof(T) <= m_data.size(), "read past end of file");
			T value = 0;
			for (std::size_t k = 0; k < sizeof(T); ++k)
			{
				value |= static_cast<T>(static_cast<T>(m_data[m_position + k]) << (k * units::bits_per_byte));
			}
			m_position += sizeof(T);
			return value;
		}

		[[nodiscard]] std::span<const std::uint8_t> read_bytes(std::size_t count)
		{
			require(m_position + count <= m_data.size(), "read past end of file");
			auto bytes = m_data.subspan(m_position, count);
			m_position += count;
			return bytes;
		}

		[[nodiscard]] std::string read_fixed_string(std::size_t count)
		{
			const auto bytes = read_bytes(count);
			return std::string(bytes.begin(), std::find(bytes.begin(), bytes.end(), std::uint8_t{0}));
		}

		void require(bool condition, std::string_view what) const
		{
			if (!condition)
			{
				throw std::runtime_error(std::format("{}: {}", m_description, what));
			}
		}

	private:
		std::span<const std::uint8_t> m_data;
		std::string m_description;
		std::size_t m_position = 0;
	};

	struct map_section_entry
	{
		std::uint16_t id = 0;
		std::uint16_t flags = 0;
		std::uint32_t offset = 0;
		std::uint32_t stored_size = 0;
		std::uint32_t raw_size = 0;
	};

	// What the fixed header yields: its values plus how many section table entries follow.
	struct parsed_map_header
	{
		map_header_info info;
		std::uint16_t section_count = 0;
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
