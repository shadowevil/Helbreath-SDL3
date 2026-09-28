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

	// Declares that the enclosing scope IS a map load, so decoding tile sheet pixels is expected here.
	//
	// Why this exists: tile sheet decode is genuinely deferred now, and the whole point of deferring is
	// to decode FEWER sheets during a load - never to move a decode out of the load and into a frame. A
	// stall mid-play is a worse outcome than a slow load. Outside a scope like this one,
	// tile_sheet_set::decoded() reports the decode loudly (a log warning, and a client.warnings journal
	// event in a testing build) instead of letting a frame hitch pass unnoticed.
	//
	// Re-entrant (a nested scope just nests) and MAIN-THREAD-ONLY by design: every map load and every
	// atlas build runs on the frame-pump thread, so a plain counter is the honest signal here - an
	// atomic would imply a threading story that does not exist.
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
	};

	// Loads a tile sheet GROUP from the mounted archive set (a split "<base>1", "<base>2", ... group) and
	// hands its sheets out on demand. Shared by the tile atlas and the holiday-overlay path
	// (tile_variant). Move-only (owns the sheet buffers).
	//
	// The construction is DELIBERATELY PIXEL-FREE: it takes the group's frames and dimensions from the
	// archive directory, and each sheet's pixels are read + decoded on its first decoded() call. That is
	// the whole saving - the tile group is 44 sheets decoding to ~194 MB of RGBA (~254 ms in Release,
	// ~2.9 s in Debug), while a single map references between 1 and 19 of them and the town map
	// references 3. The atlas packer only ever asks for the sheets the map's tile_ids resolve to, so a
	// map now pays for those and nothing else.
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
		// Reports a decode happening outside any tile_sheet_load_scope - i.e. inside a frame rather than
		// inside a load. No-op while a scope is open, which is the normal case.
		void report_late_decode(std::size_t sprite_index, const sprite_sheet_slot& slot) const;

		std::string m_base_prefix;                 // kept for diagnostics: names the group in a warning
		std::vector<sprite_sheet_slot> m_slots;    // the group's frames + dimensions + pixel handles
		std::vector<decoded_tile_sheet> m_decoded; // per-sheet pixel cache, filled on first decoded()
	};

} // namespace hb::client
