#pragma once

#include "snow_look.h"

#include "shared/game/object_footprint.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{
	// HB-0905: the drifts against objects (snow.md sect. 4 "drifts against objects"), the art half baked offline by
	// src/tools/snow_painter/export_caps.py into general.hba: data/snow_bases.bin, for every object display id that is not
	// only a decal. Per art column: its lowest opaque px (alpha >= 128) and a strip of the wall's light round it. The
	// client gates the columns by the placement's own footprint (snow_layer.js baseOf), seeds the ground bank from them
	// (snow_field) and composites the front mound drawn in the object's depth slot (snow_layer.js baseLip).
	//
	// data/snow_bases.bin, little endian: "HBSB", u16 version, u16 count, u8 strip rows above a base px, u8 strip rows
	// below it; then per entry: u16 display id, u16 art w, u16 art h, u8 bank shade x255, u8 flags (0), u16 base columns;
	// per base column u16 art x, i16 lowest opaque row; then per base column its strip, rows (lowest - above) ..
	// (lowest + below): 0 = no art there (alpha 0 or past the art), else 1 + the wall's light (its local mean luminance
	// over the art's 90th percentile, at most 1) x 254.
	class snow_bases
	{
	public:
		static constexpr std::string_view data_entry = "data/snow_bases.bin";

		// One display id's baked art facts.
		struct base_art
		{
			std::uint16_t display_id = 0;
			int art_width = 0;
			int art_height = 0;
			double bank_shade = 0.0;            // the bank's shading share (painted per object in the cap editor)
			std::vector<std::int16_t> bottom;   // per art column: the lowest opaque row, -1 none
			std::vector<std::int32_t> strip_at; // per art column: its strip's offset into strips, -1 none
			std::vector<std::uint8_t> strips;
		};

		// A placement's base (snow_layer.js baseOf): the art columns whose lowest px lands on the ground inside the
		// column's front-most footprint tile, and whether each is on the camera-facing front edge.
		struct object_base
		{
			const base_art* art = nullptr;
			int left = 0;                     // art column of bottom[0]
			std::vector<std::int16_t> bottom; // per column from left: the lowest opaque row, -1 not a base
			std::vector<std::uint8_t> front;  // per column from left: 1 on the front edge
			int top = 0;                      // the mound's rect against the art's top-left (art px)
			int width = 0;
			int height = 0;
			[[nodiscard]] bool empty() const { return art == nullptr || width <= 0 || height <= 0; }
		};

		// What a mound composites under.
		struct lip_params
		{
			double depth = 0.0;
			bool sun = true;
			snow_look look{};
		};

		// Parses the table once (an empty or bad entry is logged and leaves no bases). The bytes are copied.
		void load(std::span<const std::uint8_t> bytes);
		[[nodiscard]] bool is_loaded() const { return m_loaded; }
		[[nodiscard]] std::size_t count() const { return m_arts.size(); }

		// The baked facts of display id at the art size the client draws, or nullptr (none, or baked for another size).
		[[nodiscard]] const base_art* find(std::uint16_t display_id, int art_width, int art_height) const;
		// The placement's base: art drawn with its top-left at (pivot_x, pivot_y) from the anchor tile's, standing on
		// footprint (empty: the anchor tile alone, the painter's default). Empty when no column stands on the ground.
		[[nodiscard]] object_base gate(const base_art& art, int pivot_x, int pivot_y,
		                               std::span<const hb::shared::game::footprint_offset> footprint) const;
		// The front mound of base at the params (snow_layer.js baseLip through the shared edge rule), RGBA over the
		// base's rect (base.left, base.top, base.width x base.height). All transparent when the look has no wrap.
		[[nodiscard]] std::vector<std::uint8_t> compose_lip(const object_base& base, const lip_params& chosen) const;

	private:
		static constexpr std::uint16_t format_version = 1;

		// the strip byte of column x (art px) at row y, 0 where there is none
		[[nodiscard]] std::uint8_t strip_value(const base_art& art, int x, int y) const;

		std::vector<base_art> m_arts; // fixed once loaded: composites on workers read it
		std::unordered_map<std::uint16_t, std::size_t> m_by_id;
		int m_strip_up = 0;
		int m_strip_down = 0;
		bool m_loaded = false;
	};
}
