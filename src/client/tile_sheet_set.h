#pragma once

#include "asset_archives.h"

#include "shared/game/sprite_sheet.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// One RGBA tile sheet's pixels, handed out for atlas packing.
	struct decoded_tile_sheet
	{
		std::vector<std::uint8_t> pixels; // RGBA, width * height * 4
		int width = 0;
		int height = 0;
		bool loaded = false;
		bool failed = false;
	};

	// Marks the enclosing scope as a map load, where tile sheet decodes belong; a decode outside one is
	// reported as a frame hitch. Re-entrant and main-thread-only (every load runs on the frame pump).
	class tile_sheet_load_scope
	{
	public:
		tile_sheet_load_scope();
		~tile_sheet_load_scope();

		tile_sheet_load_scope(const tile_sheet_load_scope&) = delete;
		tile_sheet_load_scope& operator=(const tile_sheet_load_scope&) = delete;
		tile_sheet_load_scope(tile_sheet_load_scope&&) = delete;
		tile_sheet_load_scope& operator=(tile_sheet_load_scope&&) = delete;

		// Whether any load scope is currently open.
		[[nodiscard]] static bool active();

	private:
		// A counter, not a flag, so a nested scope cannot close the outer one early.
		static inline int m_open_scopes = 0;
	};

	// A split tile sheet group ("<base>1", "<base>2", ...) for the atlas and the overlay path. Construction
	// is pixel-free: each sheet decodes on first request, so a map pays only for the sheets it uses.
	class tile_sheet_set
	{
	public:
		// Reads the split group's directory (e.g. base "sprites/tiles"). An empty/absent group yields zero
		// sheets. No pixels are decoded here.
		tile_sheet_set(const asset_archives& archives, std::string_view base_prefix);

		tile_sheet_set(tile_sheet_set&&) = default;
		tile_sheet_set& operator=(tile_sheet_set&&) = default;
		tile_sheet_set(const tile_sheet_set&) = delete;
		tile_sheet_set& operator=(const tile_sheet_set&) = delete;

		[[nodiscard]] std::size_t sprite_count() const { return m_slots.size(); }

		// The frame table of sheet `index` (the atlas packer reads a cell's frame rect from here). Comes
		// from the archive directory, so it is available WITHOUT decoding that sheet's pixels.
		[[nodiscard]] const std::vector<hb::shared::sprite_sheet::sprite_frame>& frames_at(std::size_t index) const
		{
			return m_slots[index].frames;
		}

		// The RGBA pixels of sheet `index`, read + decoded on first request and cached for this set's
		// lifetime. nullptr, logged once, when the index is out of range, the sheet is an empty/gap slot,
		// or the decode failed.
		[[nodiscard]] const decoded_tile_sheet* decoded(std::size_t sprite_index);

	private:
		static constexpr int bytes_per_kilobyte = 1024;

		// Reports a decode outside any tile_sheet_load_scope - inside a frame rather than a load.
		void report_late_decode(std::size_t sprite_index, const sprite_sheet_slot& slot) const;

		std::string m_base_prefix;                 // kept for diagnostics: names the group in a warning
		std::vector<sprite_sheet_slot> m_slots;    // the group's frames + dimensions + pixel handles
		std::vector<decoded_tile_sheet> m_decoded; // per-sheet pixel cache, filled on first decoded()
	};

} // namespace hb::client
