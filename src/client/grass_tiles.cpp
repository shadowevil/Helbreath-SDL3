#include "grass_tiles.h"
#include "client_config.h"

#include "shared/util/log.h"

#include <algorithm>
#include <charconv>
#include <exception>
#include <limits>
#include <string>
#include <system_error>
#include <utility>

namespace hb::client
{
	namespace
	{
		constexpr std::string_view look_key = "look";
		constexpr std::string_view globals_key = "globals";
		constexpr std::string_view passes_key = "passes";
		constexpr std::string_view view_key = "view";
		constexpr std::string_view tiles_key = "tiles";
		// walls: [{"map": name, "tiles": [x, y, x, y, ...]}] (HB-0816)
		constexpr std::string_view walls_key = "walls";
		constexpr std::string_view walls_map_key = "map";
		constexpr std::size_t wall_pair = 2;
		constexpr std::string_view id_key = "id";
		constexpr std::string_view rows_key = "rows";
		constexpr std::string_view full_key = "full";
		constexpr std::string_view dense_key = "dense";
		constexpr std::string_view colour_key = "colour";
		constexpr std::string_view colour_root = "root"; // the blade takes its root pixel's colour (no stretch)
		constexpr std::string_view decals_key = "decals";
		constexpr std::string_view decals_as_objects = "object"; // the client rule; "ground" is a painter preview only
		constexpr std::string_view decals_block_roots_key = "decals_block_roots";
		constexpr std::string_view roots_under_art_key = "roots_under_art";
		constexpr std::string_view pass_mask_key = "mask";
		constexpr std::string_view pass_mask_dense = "dense";
		constexpr std::string_view pass_on_key = "on";
		constexpr std::string_view pass_bald_mode_key = "bald_mode"; // HB-0816: "noise" (the default) or "connected"
		constexpr std::string_view pass_bald_mode_connected = "connected";
		// the look's keys (painted_grass.json "look.globals" and "look.passes[]"), as the grass painter writes them
		constexpr std::string_view global_speed_key = "speed";
		constexpr std::string_view global_gust_key = "gust";
		constexpr std::string_view global_variance_key = "variance";
		constexpr std::string_view global_base_dark_key = "base_dark";
		constexpr std::string_view global_tip_light_key = "tip_light";
		constexpr std::string_view global_edge_fade_key = "edge_fade";
		constexpr std::string_view global_bald_tint_key = "bald_tint";
		constexpr std::string_view global_mound_shade_key = "mound_shade";
		constexpr std::string_view pass_noise_key = "noise";
		constexpr std::string_view pass_clumps_key = "clumps";
		constexpr std::string_view pass_dense_overrides_bald_key = "dense_overrides_bald";
		constexpr std::string_view pass_density_key = "density";
		constexpr std::string_view pass_tuft_size_key = "tuft_size";
		constexpr std::string_view pass_spacing_key = "spacing";
		constexpr std::string_view pass_fan_key = "fan";
		constexpr std::string_view pass_height_min_key = "height_min";
		constexpr std::string_view pass_height_max_key = "height_max";
		constexpr std::string_view pass_sway_key = "sway";
		constexpr std::string_view pass_flicker_key = "flicker";
		constexpr std::string_view pass_patchiness_key = "patchiness";
		constexpr std::string_view pass_patch_size_key = "patch_size";
		constexpr std::string_view pass_seed_key = "seed";
		constexpr std::string_view pass_clump_radius_key = "clump_radius";
		constexpr std::string_view pass_clump_variance_key = "clump_variance";
		constexpr std::string_view pass_clump_merge_key = "clump_merge";
		constexpr std::string_view pass_dome_shape_key = "dome_shape";
		constexpr std::string_view pass_dome_lean_key = "dome_lean";
		constexpr std::string_view pass_bald_coverage_key = "bald_coverage";
		constexpr std::string_view pass_bald_size_key = "bald_size";
		constexpr std::string_view pass_bald_edge_softness_key = "bald_edge_softness";
		constexpr std::string_view pass_stray_blades_key = "stray_blades";
		// look.high: the High blade's shape (HB-0745)
		constexpr std::string_view high_key = "high";
		constexpr std::string_view high_blade_width_key = "blade_width";
		constexpr std::string_view high_taper_key = "taper";
		constexpr std::string_view high_midrib_key = "midrib";
		// look.variation: the meadow, height skew and tuft variance swings (HB-0812), each optional
		constexpr std::string_view variation_key = "variation";
		constexpr std::string_view variation_meadow_size_key = "meadow_size";
		constexpr std::string_view variation_meadow_height_key = "meadow_height";
		constexpr std::string_view variation_meadow_fullness_key = "meadow_fullness";
		constexpr std::string_view variation_height_skew_key = "height_skew";
		constexpr std::string_view variation_tuft_variance_key = "tuft_variance";
		constexpr std::string_view variation_blade_spread_key = "blade_spread";
		// look.object_reach: an object's press past its footprint, a share of the tile size (HB-0745)
		constexpr std::string_view object_reach_key = "object_reach";
		// look.globals.feet_cover: how far above a body's feet line grass in front of it draws, world px (HB-0827)
		constexpr std::string_view feet_cover_key = "feet_cover";
		// object_displacement: {"default": w, "objects": [{"display_id": n, "weight": w}, ...]} (HB-0745)
		constexpr std::string_view displacement_key = "object_displacement";
		constexpr std::string_view displacement_weight_key = "weight";
		// object_intrusion: {"default": s, "objects": [{"display_id": n, "scale": s}, ...]} (HB-0808), the same shape
		constexpr std::string_view intrusion_key = "object_intrusion";
		constexpr std::string_view intrusion_scale_key = "scale";
		constexpr std::string_view object_values_default_key = "default";
		constexpr std::string_view object_values_objects_key = "objects";
		constexpr std::string_view object_values_display_id_key = "display_id";
		constexpr std::int64_t first_display_id = 1;
		constexpr std::int64_t last_display_id = std::numeric_limits<std::uint16_t>::max();
		constexpr std::size_t row_hex_digits = 8;
		constexpr int hex_base = 16;
		constexpr int msb_bit = 31;
		constexpr std::uint32_t all_pixels = 0xFFFFFFFFU;
		constexpr std::int64_t first_tile_id = 1; // 0 is "no tile"
		constexpr std::int64_t last_tile_id = std::numeric_limits<std::uint16_t>::max();

		// 32 rows of 8 hex digits into `out`; false when it is not that shape
		[[nodiscard]] bool read_rows(const nlohmann::json& rows, grass_tiles::bit_rows& out)
		{
			if (!rows.is_array() || rows.size() != out.size())
			{
				return false;
			}
			for (std::size_t y = 0; y < out.size(); ++y)
			{
				const nlohmann::json& row = rows[y];
				const std::string text = row.is_string() ? row.get<std::string>() : std::string{};
				std::uint32_t bits = 0;
				const std::from_chars_result parsed = std::from_chars(text.data(), text.data() + text.size(), bits, hex_base);
				if (text.size() != row_hex_digits || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
				{
					return false;
				}
				out[y] = bits;
			}
			return true;
		}

		[[nodiscard]] double number_or(const nlohmann::json& block, std::string_view key, double fallback)
		{
			const auto found = block.find(key);
			return found != block.end() && found->is_number() ? found->get<double>() : fallback;
		}

		[[nodiscard]] bool flag_or(const nlohmann::json& block, std::string_view key, bool fallback)
		{
			const auto found = block.find(key);
			return found != block.end() && found->is_boolean() ? found->get<bool>() : fallback;
		}
	}

	bool grass_tiles::load(const std::vector<std::uint8_t>& json_bytes)
	{
		m_tiles.clear();
		m_walls.clear();
		m_look_set = look_set{};
		m_view = view_options{};
#ifdef DEF_CLAUDE_TESTING
		m_look_source = nlohmann::json{};
#endif
		m_displace_weights.clear();
		m_displace_default = displace_weight_min;
		m_loaded = false;
		if (json_bytes.empty())
		{
			log::error("grass tiles: {} is missing - no grass blades", data_entry);
			return false;
		}
		nlohmann::json document;
		try
		{
			document = client_config::parse_with_comments(json_bytes.begin(), json_bytes.end());
		}
		catch (const std::exception& error)
		{
			log::error("grass tiles: {} parse failed: {} - no grass blades", data_entry, error.what());
			return false;
		}
		const auto look_block = document.is_object() ? document.find(look_key) : document.end();
		if (!document.is_object() || look_block == document.end() || !parse_look(*look_block, m_look_set))
		{
			log::error("grass tiles: {} needs \"look\" with \"globals\" and \"passes\" - no grass blades", data_entry);
			return false;
		}
		if (!read_tiles(document))
		{
			return false; // logged by the reader
		}
#ifdef DEF_CLAUDE_TESTING
		m_look_source = *look_block;
#endif
		read_view(document);
		read_walls(document);
		read_object_values(document, displacement_key, displacement_weight_key, displace_weight_min, displace_weight_max,
		                   m_displace_default, m_displace_weights);
		read_object_values(document, intrusion_key, intrusion_scale_key, intrusion_scale_min, intrusion_scale_max,
		                   m_intrusion_default, m_intrusion_scales);
		m_loaded = true;
		return true;
	}

	namespace
	{
		// look.high into `high` (HB-0745); a missing block keeps the defaults
		void read_high(const nlohmann::json& look_block, grass_tiles::high_shape& high)
		{
			using shape = grass_tiles::high_shape;
			const auto block = look_block.find(high_key);
			if (block == look_block.end() || !block->is_object())
			{
				return; // the defaults
			}
			high.blade_width = std::clamp(number_or(*block, high_blade_width_key, high.blade_width), shape::blade_width_min,
			                              shape::blade_width_max);
			high.taper = std::clamp(number_or(*block, high_taper_key, high.taper), shape::taper_min, shape::taper_max);
			high.midrib = std::clamp(number_or(*block, high_midrib_key, high.midrib), shape::midrib_min, shape::midrib_max);
		}

		// look.variation (HB-0812); each key clamped to the painter's range, a missing one keeps its default
		void read_variation(const nlohmann::json& look_block, grass_bake::variation_params& read)
		{
			const auto block = look_block.find(variation_key);
			if (block == look_block.end() || !block->is_object())
			{
				return; // no variation: today's look
			}
			using limits = grass_bake::variation_params;
			const auto swing = [&block](std::string_view key, double fallback)
			{
				return std::clamp(number_or(*block, key, fallback), limits::swing_min, limits::swing_max);
			};
			read.meadow_size = std::clamp(number_or(*block, variation_meadow_size_key, read.meadow_size),
			                              limits::meadow_size_min, limits::meadow_size_max);
			read.meadow_height = swing(variation_meadow_height_key, read.meadow_height);
			read.meadow_fullness = swing(variation_meadow_fullness_key, read.meadow_fullness);
			read.height_skew = swing(variation_height_skew_key, read.height_skew);
			read.tuft_variance = swing(variation_tuft_variance_key, read.tuft_variance);
			read.blade_spread = swing(variation_blade_spread_key, read.blade_spread);
		}

		// HB-0823: the painter saves object_reach with the globals; a look block's own key (the older reading) is the
		// fallback
		[[nodiscard]] double read_object_reach(const nlohmann::json& look_block, const nlohmann::json& globals,
		                                       double fallback)
		{
			const double outer = number_or(look_block, object_reach_key, fallback);
			return std::clamp(number_or(globals, object_reach_key, outer), grass_tiles::object_reach_min,
			                  grass_tiles::object_reach_max);
		}

		[[nodiscard]] grass_bake::look_globals read_globals(const nlohmann::json& globals)
		{
			grass_bake::look_globals read{};
			read.speed = number_or(globals, global_speed_key, read.speed);
			// HB-0747: held where the farthest blade tip still fits the GPU's offset (grass_bake.h max_look_gust)
			read.gust = std::clamp(number_or(globals, global_gust_key, read.gust), 0.0, grass_bake::max_look_gust);
			read.variance = number_or(globals, global_variance_key, read.variance);
			read.base_dark = number_or(globals, global_base_dark_key, read.base_dark);
			read.tip_light = number_or(globals, global_tip_light_key, read.tip_light);
			read.edge_fade = number_or(globals, global_edge_fade_key, read.edge_fade);
			read.bald_tint = number_or(globals, global_bald_tint_key, read.bald_tint);
			read.mound_shade = number_or(globals, global_mound_shade_key, read.mound_shade);
			return read;
		}

		[[nodiscard]] grass_bake::pass_params read_pass(const nlohmann::json& block)
		{
			grass_bake::pass_params pass{};
			const auto mask = block.find(pass_mask_key);
			pass.dense_only = mask != block.end() && mask->is_string() && mask->get<std::string>() == pass_mask_dense;
			const auto bald_mode = block.find(pass_bald_mode_key);
			pass.bald_connected = bald_mode != block.end() && bald_mode->is_string()
			                      && bald_mode->get<std::string>() == pass_bald_mode_connected;
			pass.noise = flag_or(block, pass_noise_key, pass.noise);
			pass.clumps = flag_or(block, pass_clumps_key, pass.clumps);
			pass.dense_overrides_bald = flag_or(block, pass_dense_overrides_bald_key, pass.dense_overrides_bald);
			pass.density = number_or(block, pass_density_key, pass.density);
			pass.tuft_size = number_or(block, pass_tuft_size_key, pass.tuft_size);
			pass.spacing = number_or(block, pass_spacing_key, pass.spacing);
			pass.fan = number_or(block, pass_fan_key, pass.fan);
			pass.height_min = number_or(block, pass_height_min_key, pass.height_min);
			pass.height_max = number_or(block, pass_height_max_key, pass.height_max);
			pass.sway = std::clamp(number_or(block, pass_sway_key, pass.sway), 0.0, grass_bake::max_pass_sway);
			pass.flicker = number_or(block, pass_flicker_key, pass.flicker);
			pass.patchiness = number_or(block, pass_patchiness_key, pass.patchiness);
			pass.patch_size = number_or(block, pass_patch_size_key, pass.patch_size);
			pass.seed = number_or(block, pass_seed_key, pass.seed);
			pass.clump_radius = number_or(block, pass_clump_radius_key, pass.clump_radius);
			pass.clump_variance = number_or(block, pass_clump_variance_key, pass.clump_variance);
			pass.clump_merge = number_or(block, pass_clump_merge_key, pass.clump_merge);
			pass.dome_shape = number_or(block, pass_dome_shape_key, pass.dome_shape);
			pass.dome_lean = number_or(block, pass_dome_lean_key, pass.dome_lean);
			pass.bald_coverage = number_or(block, pass_bald_coverage_key, pass.bald_coverage);
			pass.bald_size = std::clamp(number_or(block, pass_bald_size_key, pass.bald_size),
			                            grass_bake::pass_params::bald_size_min, grass_bake::pass_params::bald_size_max);
			pass.bald_edge_softness = number_or(block, pass_bald_edge_softness_key, pass.bald_edge_softness);
			pass.stray_blades = number_or(block, pass_stray_blades_key, pass.stray_blades);
			return pass;
		}
	} // namespace

	bool grass_tiles::parse_look(const nlohmann::json& look_block, look_set& out)
	{
		if (!look_block.is_object() || !look_block.contains(globals_key) || !look_block[globals_key].is_object()
		    || !look_block.contains(passes_key) || !look_block[passes_key].is_array())
		{
			return false;
		}
		look_set read{};
		const nlohmann::json& globals = look_block[globals_key];
		read.look.globals = read_globals(globals);
		for (const nlohmann::json& block : look_block[passes_key])
		{
			if (!block.is_object() || !flag_or(block, pass_on_key, true))
			{
				continue; // a pass switched off in the painter grows nothing
			}
			read.look.passes.push_back(read_pass(block));
		}
		read_high(look_block, read.high);
		read_variation(look_block, read.look.variation);
		read.object_reach = read_object_reach(look_block, globals, read.object_reach);
		read.feet_cover = std::clamp(number_or(globals, feet_cover_key, read.feet_cover), feet_cover_min, feet_cover_max);
		out = std::move(read);
		return true;
	}

	void grass_tiles::read_object_values(const nlohmann::json& document, std::string_view block_key,
	                                     std::string_view value_key, double low, double high, double& default_value,
	                                     std::unordered_map<std::uint16_t, double>& values)
	{
		const auto block = document.find(block_key);
		if (block == document.end() || !block->is_object())
		{
			return; // every object takes the built-in default
		}
		default_value = std::clamp(number_or(*block, object_values_default_key, default_value), low, high);
		const auto objects = block->find(object_values_objects_key);
		if (objects == block->end() || !objects->is_array())
		{
			return;
		}
		std::size_t dropped = 0;
		for (const nlohmann::json& entry : *objects)
		{
			const auto id = entry.is_object() ? entry.find(object_values_display_id_key) : entry.end();
			const auto value = entry.is_object() ? entry.find(value_key) : entry.end();
			if (id == entry.end() || !id->is_number_integer() || id->get<std::int64_t>() < first_display_id
			    || id->get<std::int64_t>() > last_display_id || value == entry.end() || !value->is_number())
			{
				++dropped;
				continue;
			}
			values.insert_or_assign(static_cast<std::uint16_t>(id->get<std::int64_t>()),
			                        std::clamp(value->get<double>(), low, high));
		}
		if (dropped > 0)
		{
			log::warning("grass tiles: {} has {} malformed {} entries - those take the default", data_entry, dropped,
			             block_key);
		}
	}

	void grass_tiles::read_view(const nlohmann::json& document)
	{
		const auto view = document.find(view_key);
		if (view == document.end() || !view->is_object())
		{
			return; // the painter's defaults
		}
		const auto colour = view->find(colour_key);
		if (colour != view->end() && colour->is_string() && colour->get<std::string>() == colour_root)
		{
			m_view.stretch_share = 0.0;
		}
		const auto decals = view->find(decals_key);
		if (decals != view->end() && decals->is_string() && decals->get<std::string>() != decals_as_objects)
		{
			log::warning("grass tiles: {} view decals \"{}\" is a painter preview - the client sorts decals as objects",
			             data_entry, decals->get<std::string>());
		}
		m_view.decals_block_roots = flag_or(*view, decals_block_roots_key, m_view.decals_block_roots);
		m_view.roots_under_art = flag_or(*view, roots_under_art_key, m_view.roots_under_art);
	}

	bool grass_tiles::read_tiles(const nlohmann::json& document)
	{
		const auto tiles = document.find(tiles_key);
		if (tiles == document.end() || !tiles->is_array())
		{
			log::error("grass tiles: {} needs a \"tiles\" array - no grass blades", data_entry);
			return false;
		}
		std::size_t dropped = 0;
		for (const nlohmann::json& entry : *tiles)
		{
			const auto id = entry.is_object() ? entry.find(id_key) : entry.end();
			if (!entry.is_object() || id == entry.end() || !id->is_number_integer() || id->get<std::int64_t>() < first_tile_id
			    || id->get<std::int64_t>() > last_tile_id)
			{
				++dropped;
				continue;
			}
			tile_mask mask{};
			if (flag_or(entry, full_key, false))
			{
				mask.grass.fill(all_pixels);
			}
			else if (!entry.contains(rows_key) || !read_rows(entry[rows_key], mask.grass))
			{
				++dropped;
				continue;
			}
			if (entry.contains(dense_key) && !read_rows(entry[dense_key], mask.dense))
			{
				mask.dense.fill(0); // a malformed Dense layer is dropped; its grass stays
				++dropped;
			}
			m_tiles.insert_or_assign(static_cast<std::uint16_t>(id->get<std::int64_t>()), mask);
		}
		if (dropped > 0)
		{
			log::warning("grass tiles: {} has {} malformed tile entries - those tiles grow no grass", data_entry, dropped);
		}
		return true;
	}

	void grass_tiles::read_walls(const nlohmann::json& document)
	{
		const auto walls = document.find(walls_key);
		if (walls == document.end() || !walls->is_array())
		{
			return; // no walls: a connected patch is stopped by the mask alone
		}
		std::size_t dropped = 0;
		for (const nlohmann::json& entry : *walls)
		{
			const auto name = entry.is_object() ? entry.find(walls_map_key) : entry.end();
			const auto tiles = entry.is_object() ? entry.find(tiles_key) : entry.end();
			if (name == entry.end() || !name->is_string() || tiles == entry.end() || !tiles->is_array()
			    || tiles->size() % wall_pair != 0
			    || !std::ranges::all_of(*tiles, [](const nlohmann::json& value) { return value.is_number_integer(); }))
			{
				++dropped;
				continue;
			}
			std::vector<std::int32_t>& cells = m_walls[name->get<std::string>()];
			cells.reserve(tiles->size());
			for (const nlohmann::json& value : *tiles)
			{
				cells.push_back(value.get<std::int32_t>());
			}
		}
		if (dropped > 0)
		{
			log::warning("grass tiles: {} has {} malformed walls entries - those maps have no bald walls", data_entry,
			             dropped);
		}
	}

	std::vector<std::uint8_t> grass_tiles::walls_for(std::string_view map_name, int width, int height) const
	{
		std::vector<std::uint8_t> out(static_cast<std::size_t>(width) * height, 0);
		const auto found = m_walls.find(std::string(map_name));
		if (found == m_walls.end())
		{
			return out;
		}
		const std::vector<std::int32_t>& cells = found->second;
		for (std::size_t i = 0; i + 1 < cells.size(); i += wall_pair)
		{
			const std::int32_t x = cells[i];
			const std::int32_t y = cells[i + 1];
			if (x >= 0 && y >= 0 && x < width && y < height)
			{
				out[static_cast<std::size_t>(y) * width + x] = 1;
			}
		}
		return out;
	}

	grass_tiles::tile_window grass_tiles::window_for(int chunk_x, int chunk_y, std::span<const std::uint16_t> tile_ids,
	                                                 int map_width, int map_height, const grass_bake::look& scaled,
	                                                 std::span<const std::uint8_t> walls) const
	{
		const grass_bake::bald_halo halo = grass_bake::bald_halo_of(scaled);
		// the bake's padded region, and a connected pass's halo where it reaches further (bake_input_for, fill_halo)
		const int reach_x = std::max(grass_bake::region_pad_px, halo.x_px);
		const int reach_y = std::max(grass_bake::region_pad_px, halo.y_px);
		const int left = std::max(0, chunk_x * grass_bake::chunk_px - reach_x);
		const int top = std::max(0, chunk_y * grass_bake::chunk_px - reach_y);
		const int right = std::min(map_width * tile_px, (chunk_x + 1) * grass_bake::chunk_px + reach_x);
		const int bottom = std::min(map_height * tile_px, (chunk_y + 1) * grass_bake::chunk_px + reach_y);
		tile_window window;
		window.map_width = map_width;
		window.map_height = map_height;
		window.left = left / tile_px;
		window.top = top / tile_px;
		window.width = std::max(0, std::min(map_width, (right + tile_px - 1) / tile_px) - window.left);
		window.height = std::max(0, std::min(map_height, (bottom + tile_px - 1) / tile_px) - window.top);
		// the walls only matter to a connected pass, so without one the window carries none
		const bool with_walls = halo.x_px > 0 && !walls.empty();
		const auto tiles = static_cast<std::size_t>(window.width) * window.height;
		window.ids.reserve(tiles);
		if (with_walls)
		{
			window.walls.reserve(tiles);
		}
		for (int y = window.top; y < window.top + window.height; ++y)
		{
			const std::size_t row = static_cast<std::size_t>(y) * map_width + window.left;
			window.ids.insert(window.ids.end(), tile_ids.begin() + static_cast<std::ptrdiff_t>(row),
			                  tile_ids.begin() + static_cast<std::ptrdiff_t>(row + window.width));
			if (with_walls)
			{
				window.walls.insert(window.walls.end(), walls.begin() + static_cast<std::ptrdiff_t>(row),
				                    walls.begin() + static_cast<std::ptrdiff_t>(row + window.width));
			}
		}
		return window;
	}

	void grass_tiles::fill_halo(grass_bake::bake_input& input, const tile_window& tiles) const
	{
		const grass_bake::bald_halo halo = grass_bake::bald_halo_of(input.grass_look);
		if (halo.x_px == 0)
		{
			return; // no connected pass: the bake never reads it
		}
		const int left = std::max(0, input.chunk_x * grass_bake::chunk_px - halo.x_px);
		const int top = std::max(0, input.chunk_y * grass_bake::chunk_px - halo.y_px);
		const int right = std::min(input.map_width_px, (input.chunk_x + 1) * grass_bake::chunk_px + halo.x_px);
		const int bottom = std::min(input.map_height_px, (input.chunk_y + 1) * grass_bake::chunk_px + halo.y_px);
		input.halo_tile_x = left / tile_px;
		input.halo_tile_y = top / tile_px;
		input.halo_width = std::max(0, std::min(tiles.map_width, (right + tile_px - 1) / tile_px) - input.halo_tile_x);
		input.halo_height = std::max(0, std::min(tiles.map_height, (bottom + tile_px - 1) / tile_px) - input.halo_tile_y);
		const auto halo_tiles = static_cast<std::size_t>(input.halo_width) * input.halo_height;
		input.halo_mask_of.assign(halo_tiles, grass_bake::halo_no_mask);
		input.halo_walls.assign(halo_tiles, 0);
		// each distinct tile's rows copied once
		std::unordered_map<std::uint16_t, std::uint16_t> copied;
		for (int ty = 0; ty < input.halo_height; ++ty)
		{
			for (int tx = 0; tx < input.halo_width; ++tx)
			{
				const int map_x = input.halo_tile_x + tx;
				const int map_y = input.halo_tile_y + ty;
				const std::size_t at = static_cast<std::size_t>(ty) * input.halo_width + tx;
				input.halo_walls[at] = tiles.walled(map_x, map_y) ? 1 : 0;
				const std::uint16_t tile_id = tiles.id_at(map_x, map_y);
				const auto found = m_tiles.find(tile_id);
				if (found == m_tiles.end())
				{
					continue;
				}
				auto [entry, fresh] = copied.try_emplace(tile_id, static_cast<std::uint16_t>(input.halo_masks.size()));
				if (fresh)
				{
					grass_bake::tile_rows rows = found->second;
					for (std::size_t row = 0; row < rows.dense.size(); ++row)
					{
						rows.dense[row] &= rows.grass[row];
					}
					input.halo_masks.push_back(rows);
				}
				input.halo_mask_of[at] = entry->second;
			}
		}
	}

	grass_bake::bake_input grass_tiles::bake_input_for(int chunk_x, int chunk_y, const tile_window& tiles,
	                                                   std::int64_t map_seed, const grass_bake::look& scaled) const
	{
		grass_bake::bake_input input;
		input.chunk_x = chunk_x;
		input.chunk_y = chunk_y;
		input.map_width_px = tiles.map_width * tile_px;
		input.map_height_px = tiles.map_height * tile_px;
		input.region_x = std::max(0, chunk_x * grass_bake::chunk_px - grass_bake::region_pad_px);
		input.region_y = std::max(0, chunk_y * grass_bake::chunk_px - grass_bake::region_pad_px);
		const int right = std::min(input.map_width_px, (chunk_x + 1) * grass_bake::chunk_px + grass_bake::region_pad_px);
		const int bottom = std::min(input.map_height_px, (chunk_y + 1) * grass_bake::chunk_px + grass_bake::region_pad_px);
		input.region_width = std::max(0, right - input.region_x);
		input.region_height = std::max(0, bottom - input.region_y);
		input.mask.assign(static_cast<std::size_t>(input.region_width) * input.region_height, grass_bake::pixel_bare);
		input.map_seed = map_seed;
		input.grass_look = scaled;
		for (int y = input.region_y; y < bottom; ++y)
		{
			const int tile_y = y / tile_px;
			const auto row_in_tile = static_cast<std::size_t>(y % tile_px);
			std::uint8_t* row = input.mask.data() + static_cast<std::size_t>(y - input.region_y) * input.region_width;
			// one tile's run of the row at a time: a single table lookup each
			for (int x = input.region_x; x < right;)
			{
				const int tile_x = x / tile_px;
				const int run_end = std::min(right, (tile_x + 1) * tile_px);
				const auto found = m_tiles.find(tiles.id_at(tile_x, tile_y));
				if (found != m_tiles.end())
				{
					const std::uint32_t grass = found->second.grass[row_in_tile];
					const std::uint32_t dense = found->second.dense[row_in_tile] & grass;
					for (int px = x; px < run_end; ++px)
					{
						const std::uint32_t bit = 1U << (msb_bit - px % tile_px);
						row[px - input.region_x] = (dense & bit) != 0   ? grass_bake::pixel_dense
						                           : (grass & bit) != 0 ? grass_bake::pixel_grass
						                                                : grass_bake::pixel_bare;
					}
				}
				x = run_end;
			}
		}
		fill_halo(input, tiles);
		return input;
	}

}
