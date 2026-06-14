#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hb::tools::assetc
{

// Raw .amd tile attribute bits (byte 8 of each 10-byte record). Across all 79 shipped
// maps these never combine - each tile carries at most one bit. These are the ORIGINAL
// bit values; the converter maps them to our own named map flags (see shared map_file.h).
namespace amd_attribute
{
	enum bits : std::uint8_t
	{
		none = 0x00,
		farm = 0x20,
		teleport = 0x40,
		blocked = 0x80,
	};
}

// One loaded original map, planar (structure-of-arrays). Mirrors the verified mapedit
// reader (docs/analysis/refined/asset-formats.md, section 1.1). The 10th record byte
// (uninitialized 1999 editor memory) is dropped. assetc keeps its own copy so it never
// depends on the shelved mapedit project.
struct amd_map
{
	std::string name; // lowercase file stem
	std::filesystem::path path;
	int width = 0;
	int height = 0;
	std::vector<std::uint16_t> floor_id;
	std::vector<std::uint16_t> floor_frame;
	std::vector<std::uint16_t> object_id;
	std::vector<std::uint16_t> object_frame;
	std::vector<std::uint8_t> attributes;

	[[nodiscard]] std::size_t index(int x, int y) const
	{
		return static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
	}
};

// Parses the 256-byte ASCII header + 10-byte tile records. Throws std::runtime_error on
// malformed input.
[[nodiscard]] amd_map load_amd(const std::filesystem::path& path);

} // namespace hb::tools::assetc
