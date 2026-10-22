#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp> // read_painted takes the parsed document

#include "shared/game/tile_geometry.h" // tile_pixels

namespace hb::client
{

	// Which ground tiles show water, from `data/water_tiles.json` in general.hba (HB-0714): a visual table, read by the
	// animated water and meant for anything else that draws on water (rain, ambient fish). Gameplay - fishing, the
	// server - keeps the map's water flag. Loaded once; a missing or corrupt file leaves it empty (no animated water).
	class water_tiles
	{
	public:
		// where the table lives inside general.hba
		static constexpr std::string_view data_entry = "data/water_tiles.json";

		enum class kind : std::uint8_t
		{
			none,   // not water to the eye
			full,   // water edge to edge
			masked, // only its blue-grey pixels are water (rocky shores, canal walls, pillars)
			painted, // exactly the pixels painted by hand (tiles no colour rule reads, like a bridge over dark water)
		};

		// Parses the table; false (with one error line) when it is missing or not the expected shape.
		bool load(const std::vector<std::uint8_t>& json_bytes);

		[[nodiscard]] bool is_loaded() const { return m_loaded; }
		[[nodiscard]] kind kind_of(std::uint16_t tile_id) const;
		// Whether the tile's water edges get no shore foam (a canal's near lip: the wall in front hides the waterline).
		[[nodiscard]] bool no_foam(std::uint16_t tile_id) const;

		static constexpr int tile_px = hb::shared::game::tile_pixels;
		static constexpr std::size_t tile_pixel_count = static_cast<std::size_t>(tile_px) * tile_px;
		using pixel_mask = std::array<std::uint8_t, tile_pixel_count>; // 1 = water, row-major
		// A painted tile's pixels, or nullptr when the tile is not painted.
		[[nodiscard]] const pixel_mask* painted_mask(std::uint16_t tile_id) const;
		// A painted tile's shore pixels (1 = shore, never on a water pixel; 0 off water = solid: a pier, a wall), or
		// nullptr when it has no shore layer - then every non-water pixel is shore.
		[[nodiscard]] const pixel_mask* painted_shore(std::uint16_t tile_id) const;
		// A painted tile's "in front of water" pixels (1 = an object standing in the water, a bridge pillar: never on a
		// water pixel), or nullptr when it has no front layer. Water shapes treat them as water, but nothing ripples there.
		[[nodiscard]] const pixel_mask* painted_front(std::uint16_t tile_id) const;

	private:
		std::vector<std::uint16_t> m_full;   // sorted, unique
		std::vector<std::uint16_t> m_masked; // sorted, unique, none also in m_full
		std::vector<std::uint16_t> m_no_foam; // sorted, unique; optional in the file
		struct painted_tile
		{
			std::uint16_t id = 0;
			pixel_mask water{};
			pixel_mask shore{}; // all 0 unless has_shore; never on water or front
			pixel_mask front{}; // all 0 unless has_front; never on water
			bool has_shore = false;
			bool has_front = false;
		};
		std::vector<painted_tile> m_painted; // sorted by id; none also on full or masked; optional in the file

		// Reads the "painted" list into m_painted (a bad tile goes to m_masked instead); false when it is not an array.
		bool read_painted(const nlohmann::json& document);
		bool m_loaded = false;
	};

} // namespace hb::client
