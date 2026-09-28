#pragma once

#include <cstdint>

namespace hb::shared::game
{

	// RUNTIME TILE AND OBJECT ART GEOMETRY: the cell size, the two sheet strides, and the id -> (sprite,
	// frame) arithmetic. Nothing here allocates, opens a file or names a container.
	//
	// WHY IT IS ITS OWN HEADER. All of this used to live in tile_registry.h / object_registry.h beside the
	// two REGISTRY CLASSES, which are the append-only build-time tables that assigned these ids in the first
	// place (see those headers - the tool that drove them is gone, so nothing in src/ constructs one any
	// more). Eleven client translation units include those headers, and every one of them wants only what is
	// below - overwhelmingly just tile_pixels - while paying for <filesystem>, <map>, <optional>, <string>,
	// <string_view> and <vector> to get it. light_field.h pulling in <filesystem> for `constexpr int
	// tile_pixels = 32` is the clearest case (.claude/design/plans/cleanup_backlog.md 4b).
	//
	// The registry headers include THIS one and re-export nothing, so every existing includer keeps
	// compiling unchanged; a file that only needs geometry can include this instead and shed the rest.

	// Ground-tile side length in pixels: every runtime tile cell is 32x32 and the client renders tiles at this
	// native size. One name for the "why 32" so the tile renderers share it instead of each declaring their own.
	inline constexpr int tile_pixels = 32;

	// THE TWO RESERVED IDS. Both id spaces are 1-based with 0 meaning "nothing here", so a map cell or an
	// object slot that resolved to no art is stored as 0 and skipped before any art lookup. Free constants
	// rather than only class members (tile_registry::none / object_registry::none, which are defined as
	// these) so a renderer can test for "no tile" without pulling in the registry class.
	inline constexpr std::uint16_t tile_id_none = 0;
	inline constexpr std::uint16_t object_display_id_none = 0;

	// Runtime tile art layout. Every registered tile was written (in tile_id order) as a 32x32 opaque cell
	// into a single runtime pak, split across sprites of at most tiles_per_sheet frames (each sprite is one
	// packed sheet, kept under the pak's frame cap). A tile_id therefore resolves to its (sprite, frame) cell
	// by simple arithmetic - no extra table needed - so the client can decode only the cells a given map uses
	// straight into its per-map GPU atlas. THE STRIDE IS PART OF THE BAKED ART: changing it re-points every
	// existing tile_id, so it can only move together with a re-bake of the runtime tile pak.
	//
	// It must stay <= hb::shared::sprite_sheet::max_frames (1000, which it currently equals exactly). That is
	// a convention kept BY HAND: nothing static_asserts it and no loader checks a sheet's frame count, so the
	// two numbers can drift apart silently - see the note on max_frames itself.
	inline constexpr std::uint16_t tiles_per_sheet = 1000;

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

	// Runtime object art layout, mirroring the tile pak: every registered object was written (in display_id
	// order) as a keyed (colorkey->alpha) cell into one runtime pak, split across sprites of at most
	// objects_per_sheet frames. Because cells were packed in display_id order, objects_per_sheet per sprite,
	// a display_id resolves to its (sprite, frame) cell by the same arithmetic the tiles use; the per-frame
	// variable rect + pivot live in the pak frame table. Kept smaller than the tile sheet (objects are
	// larger) to bound per-sheet decode cost. Baked-in exactly as tiles_per_sheet is, and under
	// hb::shared::sprite_sheet::max_frames by the same unenforced convention.
	inline constexpr std::uint16_t objects_per_sheet = 256;

	struct object_sheet_cell
	{
		std::uint16_t sprite = 0;
		std::uint16_t frame = 0;
	};

	// Maps a 1-based display_id to its cell in the runtime object pak. display_id 0 (none) is not a
	// valid argument - callers skip "no object" cells before resolving art.
	[[nodiscard]] inline object_sheet_cell object_sheet_cell_of(std::uint16_t display_id)
	{
		const std::uint16_t index = static_cast<std::uint16_t>(display_id - 1);
		return object_sheet_cell{static_cast<std::uint16_t>(index / objects_per_sheet),
		                         static_cast<std::uint16_t>(index % objects_per_sheet)};
	}

} // namespace hb::shared::game
