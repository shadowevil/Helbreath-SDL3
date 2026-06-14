#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hb::tools::mapedit
{

// The original ground art is painted in 3x2-tile composite blocks (96x64 px textures
// split into 32x32 cells; the frame field encodes the cell position). Every shipped
// map's block grid starts at its own (0,0), so placements must land on multiples of
// these to keep block phases aligned - otherwise no canonical seam can exist.
constexpr int block_width_tiles = 3;
constexpr int block_height_tiles = 2;

// Original .amd tile attribute bits (byte 8 of each 10-byte record). Across all 79
// shipped maps these never combine - each tile carries at most one bit.
namespace tile_attribute
{
	enum type : std::uint8_t
	{
		none = 0x00,
		farm = 0x20,
		teleport = 0x40,
		blocked = 0x80,
	};
}

// One loaded original map, planar (structure-of-arrays) like the new map format will be.
struct amd_map
{
	std::string name; // lowercase file stem - the map's working identity in the editor
	std::filesystem::path path;
	int width = 0;
	int height = 0;
	std::vector<std::uint16_t> floor_id;
	std::vector<std::uint16_t> floor_frame;
	std::vector<std::uint16_t> object_id;
	std::vector<std::uint16_t> object_frame;
	std::vector<std::uint8_t> attributes;

	std::size_t index(int x, int y) const
	{
		return static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
	}
};

// Header-only scan result for the map browser (no tile payload, cheap for all 79 maps).
struct amd_entry
{
	std::string name;
	std::filesystem::path path;
	int width = 0;
	int height = 0;
};

// Parses the 256-byte ASCII header + 10-byte tile records. Format verified against both
// 1999 readers (docs/analysis/refined/asset-formats.md, section 1.1). Throws on malformed
// input; the unread 10th byte (uninitialized 1999 editor memory) is dropped here.
amd_map load_amd(const std::filesystem::path& path);

// Reads only the header of every .amd file in a directory, sorted by name.
std::vector<amd_entry> scan_mapdata(const std::filesystem::path& directory);

} // namespace hb::tools::mapedit
