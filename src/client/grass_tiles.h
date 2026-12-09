#pragma once

#include "grass_bake.h"

#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp> // the readers take the parsed document

namespace hb::client
{

	// The grass table, `data/grass_tiles.json` in general.hba (HB-0742): which ground tiles grow grass blades, per
	// pixel, and the look they grow with, both baked by the grass painter's export (export_grass.py), so the client
	// never reads tile art for it. Loaded once; a missing or corrupt file leaves it empty (no grass).
	class grass_tiles
	{
	public:
		static constexpr std::string_view data_entry = "data/grass_tiles.json";
		static constexpr int tile_px = grass_bake::tile_px;
		// one bit per pixel, bit (31 - x) of row y: the painter's 32 x 8-hex row format
		using bit_rows = grass_bake::bit_rows;

		// HB-0818: the map tiles one chunk's bake reads (its padded region and its bald halo, clamped to the map), copied
		// out on the frame in a few hundred bytes so the per-pixel input is built on the bake worker, off the frame.
		struct tile_window
		{
			int left = 0; // map tiles
			int top = 0;
			int width = 0;
			int height = 0;
			int map_width = 0;
			int map_height = 0;
			std::vector<std::uint16_t> ids; // row-major over the window
			std::vector<std::uint8_t> walls; // the same, 1 = a footprint walls the bald patches; empty = none
			[[nodiscard]] std::uint16_t id_at(int map_x, int map_y) const
			{
				return ids[static_cast<std::size_t>(map_y - top) * width + (map_x - left)];
			}
			[[nodiscard]] bool walled(int map_x, int map_y) const
			{
				return !walls.empty() && walls[static_cast<std::size_t>(map_y - top) * width + (map_x - left)] != 0;
			}
		};

		// How the blades draw, as the painter's view options (`view`).
		struct view_options
		{
			double stretch_share = grass_bake::stretch_source_share; // colour from the pixels above the root; 0 = root
			bool decals_block_roots = true;  // no roots where a decal's art covers the ground
			bool roots_under_art = false;    // roots under an object's art (steps, porches); trees are always exempt
		};

		// The High quality blade's shape (`look.high`, HB-0745), tuned in the grass painter; each key is clamped to its
		// range and a missing one keeps its default.
		struct high_shape
		{
			static constexpr double blade_width_min = 1.0;
			static constexpr double blade_width_max = 6.0;
			static constexpr double taper_min = 0.2;
			static constexpr double taper_max = 2.0;
			static constexpr double midrib_min = 0.0;
			static constexpr double midrib_max = 0.5;
			double blade_width = 2.5; // the base width, world px
			double taper = 0.6;       // the half width runs (1 - f)^taper from the root (f 0) to the tip (f 1)
			double midrib = 0.18;     // the tone's lift on the centre line, falling off with the square of the distance
		};

		// How strongly a placed object bends the blades round its footprint (`object_displacement`, HB-0745): a weight
		// per object display id over 0..1 scaling the press's strength, the rest at the block's default.
		static constexpr double displace_weight_min = 0.0;
		static constexpr double displace_weight_max = 1.0;
		// How far an object's press reaches past its footprint (`look.object_reach`, HB-0745), a share of the tile's
		// size: objects stand still, so their bend hugs the footprint (the toward-viewer extra scales the same way).
		static constexpr double object_reach_min = 0.0;
		static constexpr double object_reach_max = grass_bake::object_reach_max_share;
		// 0, 0.02 and 0.05 compared in game (2026-10-24) and could not be told apart: the top of the user's "2-5% extra"
		static constexpr double object_reach_default = 0.05;
		// HB-0827: how far above a body's feet line grass in front of it may draw (`look.globals.feet_cover`, world px),
		// so grass reaches over the feet and nothing hides in tall grass
		static constexpr double feet_cover_min = 0.0;
		static constexpr double feet_cover_max = 16.0;
		static constexpr double feet_cover_default = grass_feet_cover_default_px;

		// The look as the painter authors it, parsed: what the bakes take, the High blade's shape, the object reach and
		// the feet cover.
		struct look_set
		{
			grass_bake::look look{};
			high_shape high{};
			double object_reach = object_reach_default;
			double feet_cover = feet_cover_default;
		};
		// Parses a look block (`look`: globals, passes, optional high and variation, the painter's shape) into `out`,
		// each key clamped as the table's own load does; false when it has no globals object or passes array. HB-0823:
		// the Debug grass look menu parses its edits here too, so a menu look and an exported one read the same.
		[[nodiscard]] static bool parse_look(const nlohmann::json& look_block, look_set& out);

		// HB-0808: an object's edge intrusion scale (`object_intrusion`), 0 = none .. 1 = the full depth
		static constexpr double intrusion_scale_min = 0.0;
		static constexpr double intrusion_scale_max = 1.0;

		// Parses the table; false (with one error line) when it is missing or not the expected shape.
		bool load(const std::vector<std::uint8_t>& json_bytes);

		[[nodiscard]] bool is_loaded() const { return m_loaded; }
		[[nodiscard]] const grass_bake::look& look() const { return m_look_set.look; }
		[[nodiscard]] const look_set& look_values() const { return m_look_set; }
		[[nodiscard]] const view_options& view() const { return m_view; }
		[[nodiscard]] const high_shape& high() const { return m_look_set.high; }
		[[nodiscard]] double object_reach() const { return m_look_set.object_reach; }
#ifdef DEF_CLAUDE_TESTING
		// HB-0823: the look block exactly as the archive holds it (the menu's Reset to archive and its drift check)
		[[nodiscard]] const nlohmann::json& look_source() const { return m_look_source; }
#endif
		[[nodiscard]] double displace_weight(std::uint16_t display_id) const
		{
			const auto found = m_displace_weights.find(display_id);
			return found != m_displace_weights.end() ? found->second : m_displace_default;
		}
		// HB-0808: how far grass may grow over an object's near edge, 0..1 of grass_bake::intrusion_depth_px; an object
		// not listed takes the block's default (1 with no block); the flower beds are listed at 0
		[[nodiscard]] double intrusion_scale(std::uint16_t display_id) const
		{
			const auto found = m_intrusion_scales.find(display_id);
			return found != m_intrusion_scales.end() ? found->second : m_intrusion_default;
		}
		// HB-0816: the map's footprint walls for connected bald patches (`walls`, the painter's static placements), one
		// byte per tile of a width x height map, 1 = walled; all 0 when the table lists none for it
		[[nodiscard]] std::vector<std::uint8_t> walls_for(std::string_view map_name, int width, int height) const;
		[[nodiscard]] std::size_t tile_count() const { return m_tiles.size(); }
		[[nodiscard]] bool grows(std::uint16_t tile_id) const { return m_tiles.contains(tile_id); }
		// HB-0905: a tile's grass mask (the snow field's grass pixels), or nullptr when it grows none
		[[nodiscard]] const grass_bake::tile_rows* mask_of(std::uint16_t tile_id) const
		{
			const auto found = m_tiles.find(tile_id);
			return found != m_tiles.end() ? &found->second : nullptr;
		}
		// The map tiles one chunk's bake reads, from a map's tile ids (width x height tiles, row-major). `walls` (per map
		// tile, 1 = a footprint; empty = none) is read only by a connected bald pass (HB-0816).
		[[nodiscard]] tile_window window_for(int chunk_x, int chunk_y, std::span<const std::uint16_t> tile_ids,
		                                     int map_width, int map_height, const grass_bake::look& scaled,
		                                     std::span<const std::uint8_t> walls = {}) const;
		// One chunk's bake input from its tile window: the pixel classes (grass_bake::pixel_*) around the chunk, clamped to
		// the map, the look to bake and, with a connected bald pass, the tile masks round the chunk. The client's
		// grass_field (on its bake worker) and the grass_timing bench both build their bakes here.
		[[nodiscard]] grass_bake::bake_input bake_input_for(int chunk_x, int chunk_y, const tile_window& tiles,
		                                                    std::int64_t map_seed, const grass_bake::look& scaled) const;

	private:
		using tile_mask = grass_bake::tile_rows;

		// the connected bald halo round the chunk into `input` (HB-0816)
		void fill_halo(grass_bake::bake_input& input, const tile_window& tiles) const;

		void read_view(const nlohmann::json& document);
		[[nodiscard]] bool read_tiles(const nlohmann::json& document);
		void read_walls(const nlohmann::json& document);
		// a per-display-id block {"default": v, "objects": [{"display_id": n, value_key: v}, ...]}, each value clamped
		// to [low, high]: object_displacement (weight) and object_intrusion (scale)
		void read_object_values(const nlohmann::json& document, std::string_view block_key, std::string_view value_key,
		                        double low, double high, double& default_value,
		                        std::unordered_map<std::uint16_t, double>& values);

		std::unordered_map<std::uint16_t, tile_mask> m_tiles;
		std::unordered_map<std::string, std::vector<std::int32_t>> m_walls; // map name -> flat x, y pairs
		look_set m_look_set{};
		view_options m_view{};
#ifdef DEF_CLAUDE_TESTING
		nlohmann::json m_look_source; // the look block as loaded
#endif
		std::unordered_map<std::uint16_t, double> m_displace_weights;
		double m_displace_default = displace_weight_min; // an object not listed bends nothing
		std::unordered_map<std::uint16_t, double> m_intrusion_scales;
		double m_intrusion_default = intrusion_scale_max; // with no block every object lets grass in
		bool m_loaded = false;
	};

}
