#pragma once

#include "shared/game/tile_geometry.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::game
{

	// The tile registry: the stable source of truth that decoupled maps from the original
	// sprite load order (.claude/design/decisions.md, "map tile registry"). Each distinct ground tile -
	// a unique (original floor_id, frame) pair that resolves to a 32x32 sprite cell - got a
	// stable, dense tile_id. Maps store tile_ids; this registry maps a tile_id back to its
	// source art (pak/sprite/frame) so a tool can rebuild the runtime tile pak, and re-skinning
	// tile art never touches a map.
	//
	// The registry is persisted (JSON) and was grown APPEND-ONLY, one map at a time: registering a
	// map appended only the tiles it newly introduced; existing tile_ids never move. tile_id 0 is
	// reserved as "no tile" (a map cell whose source sprite is not a 32x32 tile - e.g. a building
	// part - is ignored and stored as 0, to be revisited when objects are tackled).
	//
	// NOTHING IN src/ REGISTERS ANYTHING ANY MORE, and the tense above says so deliberately. `assetc`,
	// the tool that called get_or_add and wrote the JSON, is gone from src/tools/; the registry FILES it
	// produced are still live art data, read now by the PowerShell asset scripts, and the .map files still
	// store the tile_ids it assigned. So this class is the record of how those ids were minted and the code
	// that would mint the next batch - kept for the day the bake returns, not because something calls it.
	// Grep before assuming a caller: as of 2026-09-08 there is no C++ reference to tile_registry,
	// tile_entry, get_or_add, find, entry_of, load or save anywhere in the tree
	// (.claude/design/plans/cleanup_backlog.md 4b).
	//
	// THE LIVE HALF IS NOT HERE. tile_pixels, the sheet stride, tile_sheet_cell_of and the reserved id moved
	// to shared/game/tile_geometry.h, which this header includes - so every existing includer of this file
	// still sees all of them, and a renderer that wants only geometry can include that one instead and skip
	// <filesystem>, <map>, <optional>, <string> and <vector>.

	struct tile_entry
	{
		std::uint16_t tile_id = 0;
		std::uint16_t floor_id = 0; // original .amd floor sprite id (provenance)
		std::uint16_t frame = 0;    // original frame index within that sprite
		std::string pak;            // source tile pak (e.g. "maptiles1")
		std::uint16_t sprite = 0;   // sprite index within the pak
		std::string category;       // "tile" for now; "building"/"object" classifications later
	};

	class tile_registry
	{
	public:
		// tile_id 0 means "no tile here" (ignored / not a 32x32 tile). Defined as the free tile_id_none in
		// tile_geometry.h so the renderers can test for it without this class.
		static constexpr std::uint16_t none = tile_id_none;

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

		// Resolves a tile_id back to its entry (for a client atlas build and round-trip checks).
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
