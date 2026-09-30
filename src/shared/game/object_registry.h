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

	// The object registry: stable, append-only display_ids for map objects with their art, size and pivot (0 = none).
	// Nothing in src/ calls it any more (.claude/design/plans/cleanup_backlog.md 4b); the live geometry is tile_geometry.h.

	struct object_entry
	{
		std::uint16_t display_id = 0; // dense stable id (1-based; 0 = none)
		std::uint16_t object_id = 0;  // original .amd object sprite id (provenance / source)
		std::uint16_t frame = 0;      // original frame index within that sprite
		std::string pak;              // source object pak (e.g. "Trees1", "objects1")
		std::uint16_t sprite = 0;     // sprite index within the pak
		std::uint16_t width = 0;      // source cell width  (objects are variable-size)
		std::uint16_t height = 0;     // source cell height
		std::int16_t pivot_x = 0;     // per-frame pivot (objects anchor with a pivot)
		std::int16_t pivot_y = 0;
		std::string category;         // "decal" / "tree" / "building" / "object"
	};

	class object_registry
	{
	public:
		// display_id 0 means "no object" (an unresolved / shadow / empty cell). Defined as the free
		// object_display_id_none in tile_geometry.h so a renderer can test for it without this class.
		static constexpr std::uint16_t none = object_display_id_none;

		// Loads a registry file. A missing file yields an empty registry (not an error) so the first
		// map can start one. Returns false only on a present-but-unreadable/invalid file.
		[[nodiscard]] bool load(const std::filesystem::path& path);
		[[nodiscard]] bool save(const std::filesystem::path& path) const;

		// Returns the display_id for (object_id, frame), assigning the next free id (and recording the
		// source art + cell size/pivot) the first time the pair is seen. Append-only; stable.
		[[nodiscard]] std::uint16_t get_or_add(std::uint16_t object_id, std::uint16_t frame,
		                                       std::string_view pak, std::uint16_t sprite,
		                                       std::uint16_t width, std::uint16_t height,
		                                       std::int16_t pivot_x, std::int16_t pivot_y,
		                                       std::string_view category);

		// Non-mutating lookup of an already-registered pair.
		[[nodiscard]] std::optional<std::uint16_t> find(std::uint16_t object_id, std::uint16_t frame) const;

		// Resolves a display_id back to its entry. Returns nullptr for display_id 0 or an unknown id.
		[[nodiscard]] const object_entry* entry_of(std::uint16_t display_id) const;

		[[nodiscard]] std::size_t size() const { return m_entries.size(); }

	private:
		// a lookup key holds the id in its high half and the u16 frame in its low bits
		static constexpr int frame_bits = std::numeric_limits<std::uint16_t>::digits;

		static std::uint32_t key_of(std::uint16_t object_id, std::uint16_t frame)
		{
			return (static_cast<std::uint32_t>(object_id) << frame_bits) | frame;
		}

		std::vector<object_entry> m_entries; // index = display_id - 1 (display_id 0 is reserved)
		std::map<std::uint32_t, std::uint16_t> m_lookup;
	};

} // namespace hb::shared::game
