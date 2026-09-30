#pragma once

#include "shared/game/tile_geometry.h"

#include <cstdint>
#include <filesystem>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::game
{

	// The tile registry: stable, append-only tile_ids for each distinct 32x32 ground cell and its source art (0 = no
	// tile). Nothing in src/ calls it any more (.claude/design/plans/cleanup_backlog.md 4b); see tile_geometry.h.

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
		// a lookup key holds the id in its high half and the u16 frame in its low bits
		static constexpr int frame_bits = std::numeric_limits<std::uint16_t>::digits;

		static std::uint32_t key_of(std::uint16_t floor_id, std::uint16_t frame)
		{
			return (static_cast<std::uint32_t>(floor_id) << frame_bits) | frame;
		}

		std::vector<tile_entry> m_entries; // index = tile_id - 1 (tile_id 0 is reserved)
		std::map<std::uint32_t, std::uint16_t> m_lookup;
	};

} // namespace hb::shared::game
