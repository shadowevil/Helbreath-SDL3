#pragma once

#include "asset_archives.h"

#include "shared/game/sprite_sheet.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// The late-decode warning sizes a sheet in kilobytes.
	inline constexpr int late_decode_bytes_per_kilobyte = 1024;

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

	// Where the atlas packer reads tile sheets from: a frame table per sheet, and pixels on request.
	class tile_sheet_source
	{
	public:
		virtual ~tile_sheet_source() = default;

		[[nodiscard]] virtual std::size_t sprite_count() const = 0;
		// Sheet `index`'s frame table, from the archive directory: no pixel is decoded for it.
		[[nodiscard]] virtual const std::vector<hb::shared::sprite_sheet::sprite_frame>& frames_at(
			std::size_t index) const = 0;
		// Starts decoding these sheets ahead of decoded(); where decodes are synchronous there is nothing to do.
		virtual void request(std::span<const std::size_t> sheet_indices)
		{
			static_cast<void>(sheet_indices);
		}
		// Sheet `index`'s RGBA pixels, decoded on first request; nullptr (logged) for a gap, an out-of-range
		// index or a failed decode.
		[[nodiscard]] virtual const decoded_tile_sheet* decoded(std::size_t index) = 0;
	};

	// Reports a tile sheet decoded outside any tile_sheet_load_scope - inside a frame rather than a load.
	void report_late_tile_decode(std::string_view group, std::size_t sprite_index, const sprite_sheet_slot& slot);

	// A split tile sheet group ("<base>1", "<base>2", ...) for the overlay path. Construction is pixel-free:
	// each sheet decodes on first request, so a map pays only for the sheets it uses.
	class tile_sheet_set final : public tile_sheet_source
	{
	public:
		// Reads the split group's directory (e.g. base "sprites/tiles"). An empty/absent group yields zero
		// sheets. No pixels are decoded here.
		tile_sheet_set(const asset_archives& archives, std::string_view base_prefix);

		tile_sheet_set(tile_sheet_set&&) = default;
		tile_sheet_set& operator=(tile_sheet_set&&) = default;
		tile_sheet_set(const tile_sheet_set&) = delete;
		tile_sheet_set& operator=(const tile_sheet_set&) = delete;

		[[nodiscard]] std::size_t sprite_count() const override { return m_slots.size(); }

		[[nodiscard]] const std::vector<hb::shared::sprite_sheet::sprite_frame>& frames_at(
			std::size_t index) const override
		{
			return m_slots[index].frames;
		}

		// Read + decoded on first request and cached for this set's lifetime.
		[[nodiscard]] const decoded_tile_sheet* decoded(std::size_t sprite_index) override;

	private:
		std::string m_base_prefix;                 // kept for diagnostics: names the group in a warning
		std::vector<sprite_sheet_slot> m_slots;    // the group's frames + dimensions + pixel handles
		std::vector<decoded_tile_sheet> m_decoded; // per-sheet pixel cache, filled on first decoded()
	};

} // namespace hb::client
