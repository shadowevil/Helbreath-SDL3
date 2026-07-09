#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::game
{

// The tile registry: the stable source of truth that decouples maps from the original
// sprite load order (design/decisions.md, "map tile registry"). Each distinct ground tile -
// a unique (original floor_id, frame) pair that resolves to a 32x32 sprite cell - gets a
// stable, dense tile_id. Maps store tile_ids; this registry maps a tile_id back to its
// source art (pak/sprite/frame) so the client can build a per-map GPU atlas, and re-skinning
// tile art never touches a map.
//
// The registry is persisted (JSON) and grown APPEND-ONLY, one map at a time: registering a
// map appends only the tiles it newly introduces; existing tile_ids never move. tile_id 0 is
// reserved as "no tile" (a map cell whose source sprite is not a 32x32 tile - e.g. a building
// part - is ignored and stored as 0, to be revisited when objects are tackled).

struct tile_entry
{
	std::uint16_t tile_id = 0;
	std::uint16_t floor_id = 0; // original .amd floor sprite id (provenance)
	std::uint16_t frame = 0;    // original frame index within that sprite
	std::string pak;            // source tile pak (e.g. "maptiles1")
	std::uint16_t sprite = 0;   // sprite index within the pak
	std::string category;       // "tile" for now; "building"/"object" classifications later
};

// Runtime tile art layout. 'assetc tiles' writes every registered tile (in tile_id order) as a
// 32x32 opaque cell into a single runtime pak, split across sprites of at most tiles_per_sheet
// frames (each sprite is one packed sheet, kept under the pak's frame cap). A tile_id resolves to
// its (sprite, frame) cell by simple arithmetic - no extra table needed - so the client can decode
// only the cells a given map uses straight into its per-map GPU atlas.
inline constexpr std::uint16_t tiles_per_sheet = 1000; // must stay <= hb::shared::sprite_sheet::max_frames

// Ground-tile side length in pixels: every runtime tile cell is 32x32 and the client renders tiles at this
// native size. One name for the "why 32" so the tile renderers share it instead of each declaring their own.
inline constexpr int tile_pixels = 32;

struct tile_sheet_cell
{
	std::uint16_t sprite = 0;
	std::uint16_t frame = 0;
};

// Maps a 1-based tile_id to its cell in the runtime tile pak. tile_id 0 (none) is not a valid
// argument - callers skip "no tile" cells before resolving art.
[[nodiscard]] inline tile_sheet_cell tile_sheet_cell_of(std::uint16_t tile_id)
{
	const std::uint16_t index = static_cast<std::uint16_t>(tile_id - 1);
	return tile_sheet_cell{static_cast<std::uint16_t>(index / tiles_per_sheet),
	                       static_cast<std::uint16_t>(index % tiles_per_sheet)};
}

class tile_registry
{
public:
	// tile_id 0 means "no tile here" (ignored / not a 32x32 tile).
	static constexpr std::uint16_t none = 0;

	// Loads a registry file. A missing file yields an empty registry (not an error) so the
	// first map can start one. Returns false only on a present-but-unreadable/invalid file.
	[[nodiscard]] bool load(const std::filesystem::path& path);
	[[nodiscard]] bool save(const std::filesystem::path& path) const;

	// Returns the tile_id for (floor_id, frame), assigning the next free id (and recording
	// the source art) the first time the pair is seen. Append-only; stable across calls.
	[[nodiscard]] std::uint16_t get_or_add(std::uint16_t floor_id, std::uint16_t frame,
	                                       std::string_view pak, std::uint16_t sprite,
	                                       std::string_view category = "tile");

	// Non-mutating lookup of an already-registered pair.
	[[nodiscard]] std::optional<std::uint16_t> find(std::uint16_t floor_id, std::uint16_t frame) const;

	// Resolves a tile_id back to its entry (for the client atlas build and round-trip checks).
	// Returns nullptr for tile_id 0 or an unknown id.
	[[nodiscard]] const tile_entry* entry_of(std::uint16_t tile_id) const;

	[[nodiscard]] std::size_t size() const { return m_entries.size(); }

private:
	static std::uint32_t key_of(std::uint16_t floor_id, std::uint16_t frame)
	{
		return (static_cast<std::uint32_t>(floor_id) << 16) | frame;
	}

	std::vector<tile_entry> m_entries; // index = tile_id - 1 (tile_id 0 is reserved)
	std::map<std::uint32_t, std::uint16_t> m_lookup;
};

} // namespace hb::shared::game
