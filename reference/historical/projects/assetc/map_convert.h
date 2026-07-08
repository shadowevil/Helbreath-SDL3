#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace hb::tools::assetc
{

// One ground tile is 32x32 pixels. Anything in a map's floor layer whose source frame is not exactly this
// size is a building/object part (user rule) - ignored for now. Shared by the map convert and the tile build.
inline constexpr std::uint16_t tile_pixels = 32;

// Summary of one .amd -> .map conversion (for logging and verification).
struct map_convert_stats
{
	int width = 0;
	int height = 0;
	std::size_t tile_count = 0;
	std::size_t registered_tiles = 0; // size of the tile registry after this map
	std::size_t ignored_tiles = 0;    // cells whose source sprite is not a 32x32 tile (-> tile_id 0)
	std::size_t object_tiles = 0;
	std::size_t teleport_tiles = 0;
	std::size_t blocked_tiles = 0;
	std::size_t water_tiles = 0;
	std::size_t farm_tiles = 0;
	std::uint64_t content_hash = 0;
};

// Converts an original .amd into the compiled .map (HBM1, single tile_id plane) plus its
// server-owned sidecars. Each tile's (floor_id, frame) is resolved against the tile paks in
// tiles_dir via the original load order: a 32x32 cell is registered in the tile registry
// (append-only, persisted at registry_path) and stored as its stable tile_id; anything that
// is not a 32x32 tile (a building/object part) is ignored and stored as tile_id 0, to be
// revisited when objects are tackled. internal_name must be lowercase [a-z0-9_], 1..31 chars.
// Throws std::runtime_error on any failure.
map_convert_stats convert_amd_to_map(const std::filesystem::path& input_amd,
                                     const std::string& internal_name,
                                     const std::filesystem::path& output_map,
                                     const std::filesystem::path& registry_path,
                                     const std::filesystem::path& tiles_dir);

// Re-reads the source .amd, the produced .map, and the registry, and confirms every stored
// tile_id maps back to its source (floor_id, frame) tile-for-tile (ignored cells excepted),
// the attributes match, the content hash matches, and the sidecars reproduce the source.
// Logs each check; returns true only if every check passes.
[[nodiscard]] bool verify_round_trip(const std::filesystem::path& input_amd,
                                     const std::string& internal_name,
                                     const std::filesystem::path& output_map,
                                     const std::filesystem::path& registry_path);

// Diagnostic: reads the source .amd and reports every floor cell the converter stores as "no tile"
// (the exact resolve_floor + 32x32 condition convert_amd_to_map uses), tracing each distinct void
// (floor_id, frame) back to the original (pak, sprite) it was loaded from and why it was dropped.
// Emits one machine-parseable "VOID|pak|sprite|frame|floor_id|reason|count" line per source so a
// batch run can aggregate across maps. tiles_dir is the source pak directory (build/png_sprites).
void diagnose_unresolved_floors(const std::filesystem::path& input_amd,
                                const std::filesystem::path& tiles_dir);

} // namespace hb::tools::assetc
