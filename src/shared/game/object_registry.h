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

	// The object registry: the stable translation table for map objects, the direct analog of the
	// tile registry (.claude/design/decisions.md, "Objects - future plan"). Each distinct map object - a
	// unique (original object_id, frame) pair from the .amd object plane / the <name>.mapobj.json
	// sidecars - got a stable, dense display_id. The world server stores and streams display_ids;
	// this registry maps a display_id back to its source art (pak/sprite/frame) plus the per-frame
	// cell size and pivot the renderer needs. Unlike tiles (uniform 32x32, opaque, no pivot),
	// objects are variable-size, pivoted and colorkey-transparent, so size/pivot are persisted.
	//
	// Persisted (JSON) and grown APPEND-ONLY, one map at a time: registering a map's objects
	// appended only the (object_id, frame) pairs it newly introduced; existing display_ids never
	// move. display_id 0 is reserved as "no object". Shadow sprites were never registered - the
	// original derived shadows at draw time and they carry no map placements.
	//
	// NOTHING IN src/ REGISTERS ANYTHING ANY MORE - see the same paragraph in tile_registry.h, which this
	// header is the twin of. `assetc` wrote both JSON files and is gone; the files remain live art data read
	// by the PowerShell asset scripts, and the display_ids in them are what world.db's gameobjects stream.
	// As of 2026-09-08 there is no C++ reference to object_registry, object_entry, get_or_add, find or
	// entry_of anywhere in the tree (.claude/design/plans/cleanup_backlog.md 4b).
	//
	// THE LIVE HALF IS NOT HERE. objects_per_sheet, object_sheet_cell and object_sheet_cell_of moved to
	// shared/game/tile_geometry.h, which this header includes - so every existing includer still sees them.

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
		static std::uint32_t key_of(std::uint16_t object_id, std::uint16_t frame)
		{
			return (static_cast<std::uint32_t>(object_id) << 16) | frame;
		}

		std::vector<object_entry> m_entries; // index = display_id - 1 (display_id 0 is reserved)
		std::map<std::uint32_t, std::uint16_t> m_lookup;
	};

} // namespace hb::shared::game
