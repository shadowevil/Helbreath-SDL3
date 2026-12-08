#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace hb::client
{
	// The grass blades' GPU data (HB-0745): what the field hands the renderer each frame and the records the compute
	// passes read, laid out as shaders/grass_compute.hlsl declares them (keep in step). Free of SDL, like renderer.h.

	// The Grass quality setting (user, 2026-10-24): Standard draws tapered 2-px blades at the world layer's
	// resolution, the default and the low-end path; High draws 2.5-px blades with a curved taper, a midrib and per-pixel
	// coverage at the output resolution, over the composited world.
	enum class grass_quality : std::uint8_t
	{
		standard,
		high,
	};

	// gust gain and shade are each packed into 16 bits over 0..grass_unit_range (shade stays under 1.3, the gain 1.4)
	inline constexpr double grass_unit_range = 4.0;
	inline constexpr double grass_unit_steps = 65535.0;
	inline constexpr std::uint32_t grass_position_shift = 16;
	inline constexpr std::uint32_t grass_patch_shift = 8;
	inline constexpr std::uint32_t grass_shade_shift = 16;
	inline constexpr std::uint32_t grass_keep_shift = 16;
	// a pressing tile's displace weight, 1..255 steps of 0..1
	inline constexpr double grass_press_weight_steps = 255.0;
	// HB-0884: the press map's page for a tile, in grass_pass::tile_flags above the flag byte (page + 1; 0 = none)
	inline constexpr std::uint32_t grass_press_page_shift = 8;
	// a press job's tile: x | y << 16
	inline constexpr std::uint32_t grass_press_tile_y_shift = 16;
	// HB-0827: how far above a body's feet line grass in front of it may draw by default, world px (user, 2026-11-01:
	// "start 6-8 px"); grass_tiles::feet_cover_default, here so grass_pass can default to it below grass_tiles
	inline constexpr float grass_feet_cover_default_px = 7.0f;

	// One baked blade (grass_bake::blade), 32 bytes.
	struct grass_gpu_blade
	{
		std::uint32_t position = 0;   // x | y << 16, world px
		std::uint32_t shape = 0;      // height px | patch bits << 8
		float lean = 0.0f;
		float phase = 0.0f;
		float sway = 0.0f;
		float flicker = -1.0f;
		std::uint32_t gain_shade = 0; // gust gain | shade << 16, over 0..grass_unit_range
		std::uint32_t thin_keep = 0;  // grass_bake::blade thin | keep << 16, each 0..1 over grass_unit_steps
	};
	static_assert(sizeof(grass_gpu_blade) == 32, "grass_compute.hlsl gpu_blade is 32 bytes");

	// One map tile's blades in this frame's painter order.
	struct grass_run
	{
		int chunk = 0;               // the field's chunk key (the renderer finds its blades on the GPU)
		std::uint32_t first = 0;     // the tile's first blade inside its chunk
		std::uint32_t count = 0;
	};

	// HB-0884: the press map holds, per world px of a pressed tile, what presses a blade rooted there: a page of
	// tile px x tile px per tile, made again only when what presses it changes (grass_compute.hlsl `press`)
	inline constexpr std::uint32_t grass_press_page_side_px = 32; // grass_bake::tile_px (checked in grass_field.cpp)
	inline constexpr std::uint32_t grass_press_page_px = grass_press_page_side_px * grass_press_page_side_px;
	inline constexpr std::uint32_t grass_press_px_bytes = 16; // strength, body strength, push, unused (floats)
	// the 3x3 tiles round a page's tile, rows top to bottom, each left to right
	inline constexpr std::size_t grass_press_neighbours = 9;
	inline constexpr std::size_t grass_press_weights_per_word = 4;

	// One page to make again this frame, 32 bytes: its tile and the displace weights round it (0 = not pressing).
	struct grass_press_job
	{
		std::uint32_t page = 0;
		std::uint32_t tile = 0; // x | y << grass_press_tile_y_shift
		// the neighbours' weights in 0..255 steps, a byte each from the low end of each word
		std::array<std::uint32_t, (grass_press_neighbours + grass_press_weights_per_word - 1) / grass_press_weights_per_word>
			weights{};
		// its bodies in grass_pass::pressers: those whose box reaches its tile, in the frame's order
		std::uint32_t first_body = 0;
		std::uint32_t bodies = 0;
		std::uint32_t unused = 0;
	};
	static_assert(sizeof(grass_press_job) == 32, "grass_compute.hlsl press_job is 32 bytes");

	// One body pressing the grass (grass_bake::presser with its shape placed in grass_pass::shape_cells), 32 bytes.
	struct grass_gpu_presser
	{
		float x = 0.0f;
		float y = 0.0f;
		std::int32_t left = 0;
		std::int32_t top = 0;
		std::int32_t width = 0;
		std::int32_t height = 0;
		std::uint32_t cells = 0;
		float strength = 0.0f;
	};
	static_assert(sizeof(grass_gpu_presser) == 32, "grass_compute.hlsl gpu_presser is 32 bytes");

	// One cell of a press shape: how hard and which way a blade rooted there bends.
	struct grass_shape_cell
	{
		float strength = 0.0f;
		float push = 0.0f;
	};

	// the wind's clocks, radians, wrapped on the CPU in double so they never lose precision on a long session
	struct grass_wind
	{
		std::array<float, 5> phases{}; // wave, gust, flutter, flicker's slow pulse, flicker's fast clock
		float gust = 0.0f;             // the look's globals
		float base_dark = 0.0f;
		float tip_light = 0.0f;
	};

	// High's blade shape (grass_tiles::high_shape, the grass painter's look.high)
	struct grass_high_shape
	{
		float blade_width = 2.5f; // world px at the root
		float taper = 0.6f;       // half width = blade_width / 2 * (1 - f)^taper
		float midrib = 0.18f;     // tone x (1 + midrib * (1 - across^2))
	};

	// One frame's grass blades: the runs in painter order and everything they read.
	struct grass_pass
	{
		grass_quality quality = grass_quality::standard;
		std::span<const grass_run> runs;
		// HB-0884: the press map's pages made again this frame, and what they read (empty when none changed)
		std::span<const grass_press_job> press_jobs;
		std::span<const grass_gpu_presser> pressers; // each job's bodies, one list after another
		std::span<const grass_shape_cell> shape_cells;
		std::uint32_t press_pages = 0;  // the map's page capacity: a bigger one is made fresh, every page in the jobs
		std::uint64_t press_stamp = 0;  // the jobs' stamp, handed back by renderer::grass_press_stamp once recorded
		bool press_full = true;         // the jobs remake every page in use
		// flag_width wide, from tile (flag_left, flag_top): grass_bake tile_* | press page << grass_press_page_shift
		std::span<const std::uint32_t> tile_flags;
		int flag_left = 0;
		int flag_top = 0;
		int flag_width = 0;
		std::uint32_t blade_count = 0; // the runs' blades, the frame's draw keys
		int origin_x = 0;              // target px of world (0, 0)
		int origin_y = 0;
		float keep_share = 1.0f;
		float density_share = 1.0f;    // the Density setting, eased: a tuft draws while its keep is under it
		float height_scale = 1.0f;     // the Average height setting, eased (grass_bake::height_scale)
		float object_reach_px = 0.0f;  // an object's press past its footprint (grass_tiles::object_reach x tile px)
		float object_front_px = 0.0f;  // and its extra toward the viewer, in the same ratio as a body's press
		grass_wind wind{};
		grass_high_shape high{};
		float view_tile_y = 0.0f;      // the depth stamp's row origin
		float depth_bias = 0.0f;       // tiles of headroom the stamp adds
		// HB-0747: the furthest any press this frame reaches in front of its body's anchor (world px); a pressed blade
		// yields to a body whose stamp row lies within it behind the root (grass_blades.hlsl open_at)
		float press_front_px = 0.0f;
		// HB-0827: how far above a body's feet line grass in front of it draws (grass_tiles::look_set::feet_cover, world px)
		float feet_cover_px = grass_feet_cover_default_px;
		// HB-0743: the local player's stamp row; revealed grass keeps off its body by the body rules at this row
		float bubble_row = 0.0f;
		// HB-0905: the light-snow frost, 0..1: every blade pixel leans this far toward the snow colour (the body line's w)
		float frost = 0.0f;
	};
}
