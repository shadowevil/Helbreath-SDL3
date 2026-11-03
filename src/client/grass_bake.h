#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "grass_gpu.h"                 // grass_gpu_blade
#include "shared/game/tile_geometry.h" // tile_pixels
#include "shared/util/claude_testing.h"

namespace hb::client::grass_bake
{
	// The CPU half of the grass blades (HB-0742), free of the renderer and the map so it runs on a worker: a port of
	// the grass painter's simulation (src/tools/grass_painter/sim.js, HB-0741), number for number. The chunk bake
	// places the blade roots; the GPU sways and presses them each frame (HB-0745, shaders/grass_compute.hlsl, which
	// carries sim.js windAt and the press, keep in step with the constants here).

	inline constexpr int tile_px = hb::shared::game::tile_pixels;
	inline constexpr int chunk_tiles = 8; // as the water's: one bake stays short
	inline constexpr int chunk_px = chunk_tiles * tile_px;
	inline constexpr int chunk_cells = chunk_tiles * chunk_tiles;
	inline constexpr std::size_t rgba_bytes = 4;

	// pixel classes of the mask
	inline constexpr std::uint8_t pixel_bare = 0;
	inline constexpr std::uint8_t pixel_grass = 1;
	inline constexpr std::uint8_t pixel_dense = 2; // grass + the painted Dense layer

	// sim.js constants (keep in step with it; the names are its own)
	inline constexpr int edge_blur_radius = 3;         // px: how far in from the mask edge a blade reaches full height
	inline constexpr int blur_passes = 2;
	inline constexpr int blur_reach = blur_passes * edge_blur_radius;
	inline constexpr double edge_gain = 1.6;           // the interior value that counts as a full edge
	inline constexpr double stretch_source_share = 0.4; // stretch: the blade is this share of pixels above the root
	inline constexpr double wind_wave_x = 0.045;       // per world px: neighbours share the wave's phase
	inline constexpr double wind_wave_y = 0.02;
	inline constexpr double wind_wave_rate = 1.6;
	inline constexpr double wind_wave_tuft_phase = 0.35;
	inline constexpr double wind_wave_share = 0.55;
	inline constexpr double gust_rate = 0.9;           // a narrow band ~480 px apart, ~70 px/s at speed 1
	inline constexpr double gust_x = 0.012;
	inline constexpr double gust_y = 0.005;
	inline constexpr double gust_sharpness = 5.0;
	inline constexpr double gust_gain = 2.4;
	inline constexpr double flutter_rate = 2.7;
	inline constexpr double flutter_share = 0.18;
	inline constexpr double flicker_share = 0.3;       // flicker: a few blades twitch fast for a moment now and then
	inline constexpr double flicker_slow = 0.8;
	inline constexpr double flicker_fast = 15.0;
	inline constexpr double flicker_pow = 14.0;
	inline constexpr double flicker_px = 1.6;
	inline constexpr double flicker_slow_phase = 977.0;
	inline constexpr double flicker_fast_phase = 61.0;
	inline constexpr double tuft_amp_low = 0.6;        // per-tuft sway amplitude
	inline constexpr double tuft_amp_high = 1.4;
	inline constexpr double tuft_flatten = 0.55;       // a tuft's root spread squashed in y (the ground's slant)
	inline constexpr double tuft_centre_tall = 0.35;   // blades at a tuft's centre stand this much taller than its rim
	inline constexpr double fan_px = 3.2;
	inline constexpr double lean_jitter = 0.9;
	inline constexpr double tuft_lean = 0.9;
	// HB-0827: the tallest blade (user, 2026-11-01: 32 px), the most the GPU blade texel's 5-bit rise holds
	// (grass_compute.hlsl rise_max, keep in step)
	inline constexpr int max_blade_px = 32;
	// the cap before HB-0827: a pass's blades may always reach it (tuft centres stand taller than Height max), so a look
	// authored under it grows the same blades
	inline constexpr double legacy_blade_cap_px = 12.0;
	inline constexpr int max_sway_px = 16;             // how far a blade can reach out of its cell
	inline constexpr int max_tuft_radius = 5;          // px: a root may sit this far from its tuft's site
	inline constexpr int noise_period = 256;
	inline constexpr double clump_low = 0.32;          // the noise band that turns sparse -> dense
	inline constexpr double clump_high = 0.68;
	inline constexpr double clump_gain = 1.8;
	inline constexpr double tuft_height_low = 0.65;
	inline constexpr double tuft_height_high = 1.2;
	inline constexpr std::int64_t pass_salt = 100;    // each pass's seed shifts every hash salt
	inline constexpr double clump_flatten = 0.75;
	inline constexpr double clump_radius_spread = 1.6;
	inline constexpr double clump_cell_far = 2.4;
	inline constexpr double clump_cell_near = 1.0;
	inline constexpr double clump_radius_min = 2.0;
	inline constexpr double dome_lean_px = 3.0;
	inline constexpr double dense_forced_dome = 0.9;
	inline constexpr int bald_samples = 2048;
	inline constexpr double bald_edge_min = 0.01;
	inline constexpr double bald_edge_soft = 0.12;
	inline constexpr double stray_band = 0.15;
	inline constexpr double stray_share = 0.35;
	inline constexpr double rot_c = 0.8; // the bald noise's rotated axes (about 37 and -53 degrees)
	inline constexpr double rot_s = 0.6;
	inline constexpr double bald_octave_scale = 2.3;
	inline constexpr double base_dark_gain = 0.45;
	inline constexpr double tip_light_gain = 0.45;
	inline constexpr double variance_gain = 0.6;
	inline constexpr std::array<double, 3> dirt_rgb{92.0, 72.0, 46.0};
	inline constexpr double bald_tint_alpha = 0.8;
	inline constexpr double mound_shade_alpha = 0.55;
	// variation (HB-0812, sim.js look.variation): every swing 0 is the look without it
	inline constexpr std::int64_t meadow_salt = 7001;   // one meadow field shared by every pass
	inline constexpr double meadow_contrast = 1.6;      // the raw noise sits mostly within +-0.6 of its mean
	inline constexpr double meadow_height_gain = 0.6;   // meadow_height 1: an area stands 0.4x .. 1.6x
	inline constexpr double meadow_count_gain = 0.6;    // meadow_fullness 1: tufts hold 0.4x .. 1.6x blades
	inline constexpr double skew_shorten = 0.65;        // height_skew 1: most tufts drop toward 0.35x
	inline constexpr double skew_pow = 4.0;             // only the top of u^4 stays tall
	inline constexpr double lone_share = 0.4;           // tuft_variance 1: 40 % of tufts are one blade
	inline constexpr double big_gain = 1.5;             // the rest up to 2.5x blades and spread
	inline constexpr double spread_gain = 0.7;          // blade_spread 1: a blade stands 0.3x .. 1.7x its tuft
	// connected bald (HB-0816, sim.js buildConnected): patches grow from seeds THROUGH the pass's mask, so one stops
	// where the mask breaks or a footprint walls it
	inline constexpr double bald_radius_share = 0.4;      // a patch's mean radius as a share of bald_size
	inline constexpr double bald_radius_low = 0.5;        // per-patch radius 0.5x .. 1.5x the mean
	inline constexpr double bald_radius_span = 1.0;
	inline constexpr double bald_radius_sq_mean = 1.0833; // E[(0.5 + u)^2]: the mean patch area in mean-radius units
	inline constexpr double bald_wobble = 0.8;            // the edge wanders up to +-0.8 mean radii
	inline constexpr double bald_wobble_size = 0.35;      // its noise scale as a share of bald_size
	inline constexpr double bald_edge_min_r = 0.04;       // soft-edge half width in mean radii: softness 0 .. 1
	inline constexpr double bald_edge_soft_r = 0.35;
	inline constexpr double bald_stray_r = 0.3;           // strays fade in over this many mean radii inside the edge
	inline constexpr double bald_seed_min_px = 4.0;       // the seed grid never gets finer than this
	inline constexpr double bald_radius_min_px = 1.0;
	inline constexpr double bald_coverage_ceiling = 1.0 - 1e-9; // keeps the Poisson log finite

	// One tile's grass pixels, bit (31 - x) of row y: the painter's 32 x 8-hex row format.
	using bit_rows = std::array<std::uint32_t, static_cast<std::size_t>(tile_px)>;
	struct tile_rows
	{
		bit_rows grass{};
		bit_rows dense{}; // counted only where the grass bit is set
	};

	// The look's global keys (painted_grass.json "look.globals").
	struct look_globals
	{
		double speed = 1.0;
		double gust = 0.0;
		double variance = 0.0;
		double base_dark = 0.0;
		double tip_light = 0.0;
		double edge_fade = 0.0;
		double bald_tint = 0.0;
		double mound_shade = 0.0;
	};

	// One pass's parameter block ("look.passes[]"); only passes switched on are kept.
	struct pass_params
	{
		bool dense_only = false; // "mask": "dense" grows only on the painted Dense layer
		bool noise = true;
		bool clumps = false;
		bool dense_overrides_bald = false;
		bool bald_connected = false; // "bald_mode": "connected" (HB-0816); absent or "noise" = the noise sheet
		static constexpr double bald_size_min = 8.0;   // the painter's slider range (app.js "Bald size (px)"): the
		static constexpr double bald_size_max = 512.0; // connected bake's window grows with it
		double density = 0.0; // 0..100
		double tuft_size = 1.0;
		double spacing = 2.0;
		double fan = 0.0;
		double height_min = 1.0;
		double height_max = 1.0;
		double sway = 0.0;
		double flicker = 0.0;
		double patchiness = 0.0;
		double patch_size = 1.0;
		double seed = 0.0;
		double clump_radius = 2.0;
		double clump_variance = 0.0;
		double clump_merge = 0.0;
		double dome_shape = 0.5;
		double dome_lean = 0.0;
		double bald_coverage = 0.0;
		double bald_size = 1.0;
		double bald_edge_softness = 0.0;
		double stray_blades = 0.0;
	};

	// The look's variation ("look.variation", HB-0812): the defaults are the block's absence, today's look.
	struct variation_params
	{
		static constexpr double meadow_size_min = 64.0; // the painter's slider range
		static constexpr double meadow_size_max = 1024.0;
		static constexpr double swing_min = 0.0;
		static constexpr double swing_max = 1.0;
		double meadow_size = 256.0;  // world px across one meadow cell
		double meadow_height = 0.0;  // how far tall / short areas swing the height
		double meadow_fullness = 0.0; // how far full / sparse areas swing the sites and blade counts
		double height_skew = 0.0;    // most tufts short, a few tall
		double tuft_variance = 0.0;  // lone blades beside big clumps
		double blade_spread = 0.0;   // blade heights spread inside a tuft
	};

	struct look
	{
		look_globals globals{};
		std::vector<pass_params> passes;
		variation_params variation{};
	};

	// One blade, as sim.js keeps it per root (its Float32 fields stay float, so the frame math matches).
	struct blade
	{
		std::int32_t x = 0; // root, world px
		std::int32_t y = 0;
		std::uint8_t height = 0; // px
		float lean = 0.0f;
		float phase = 0.0f;
		float sway = 0.0f;
		float gust_gain = 0.0f;
		float flicker = -1.0f; // < 0: does not flicker
		float shade = 1.0f;
		float wave = 0.0f;
		float gust = 0.0f;
		// 0..1, shared by a tuft's blades: a zoomed-out view draws only the blades under its keep share, so whole tufts
		// drop and never reshuffle
		float thin = 0.0f;
		// 0..1, shared by a tuft's blades: the Density setting's share at which the tuft first shows (it draws while the
		// share is above it), so a lower Density hides whole tufts and the rest stay put; a stray is 0
		float keep = 0.0f;
		// which of the root's 2x2 ground px are grass (the blade's colour is their average): bit 0 the root, 1 its right
		// neighbour, 2 the px above, 3 above right (patch_*)
		std::uint8_t patch = 0;
	};

	inline constexpr std::uint8_t patch_root = 1;
	inline constexpr std::uint8_t patch_right = 2;
	inline constexpr std::uint8_t patch_above = 4;
	inline constexpr std::uint8_t patch_above_right = 8;

	// One blade as the GPU holds it (grass_gpu.h).
	[[nodiscard]] grass_gpu_blade gpu_blade_of(const blade& subject);

	// A chunk bake's input, copied out of the map so the worker never reads what the frame owns.
	struct bake_input
	{
		int chunk_x = 0;
		int chunk_y = 0;
		int map_width_px = 0;
		int map_height_px = 0;
		// the mask around the chunk (pixel_* per world px), clamped to the map: region_* in world px
		int region_x = 0;
		int region_y = 0;
		int region_width = 0;
		int region_height = 0;
		std::vector<std::uint8_t> mask;
		std::int64_t map_seed = 0;
		look grass_look{}; // the authored look: the player's density and height apply per frame, never to a bake
		// HB-0816: the map tiles a connected bald pass reads round the chunk (bald_halo_of, clamped to the map): each
		// tile's mask (an index into halo_masks, or halo_no_mask) and whether a footprint walls it. Empty with no
		// connected pass. Tiles, not pixels, so the main thread copies a few KB.
		int halo_tile_x = 0;
		int halo_tile_y = 0;
		int halo_width = 0; // tiles
		int halo_height = 0;
		std::vector<std::uint16_t> halo_mask_of;
		std::vector<tile_rows> halo_masks; // dense already limited to grass
		std::vector<std::uint8_t> halo_walls;
	};
	inline constexpr std::uint16_t halo_no_mask = 0xFFFF;

	// A connected pass's patch shape (sim.js connectedShape), world px.
	struct connected_shape
	{
		double radius = 0.0; // the mean patch radius
		double edge = 0.0;   // the soft edge's half width
		double wobble = 0.0;
		double cell = 0.0;   // one candidate seed per world grid cell this wide
		double keep = 0.0;   // the share of candidates kept
		double bound = 0.0;  // a label past this is full grass whatever its wobble
		double reach = 0.0;  // how far (x px) a pixel's value can depend on the mask
	};
	[[nodiscard]] connected_shape connected_shape_of(const pass_params& pass);
	// How far round a chunk a pass's connected patches read the mask (x px; y px at clump_flatten): 0 for noise mode,
	// and at coverage 0 or 1 (no patches to grow), as sim.js connectedReach.
	struct bald_halo
	{
		int x_px = 0;
		int y_px = 0;
	};
	[[nodiscard]] bald_halo connected_reach_of(const pass_params& pass);
	// the most any of the look's passes needs; 0 with no connected pass
	[[nodiscard]] bald_halo bald_halo_of(const look& subject);

	struct bake_output
	{
		std::vector<blade> blades;                      // cell by cell, row-major, each back to front
		std::array<std::uint32_t, chunk_cells + 1> cell_start{}; // blades of cell c: [cell_start[c], cell_start[c+1])
		std::vector<std::uint8_t> tint;                 // chunk_px x chunk_px RGBA (dirt and mound shade); empty = none
	};

	// the Average height setting's 0%: the shortest grass that still reads as grass (user, 2026-10-24: "visually 0% and
	// worldly, 10%")
	inline constexpr double height_floor_share = 0.1;
	// The Average height setting (0..1, clamped) as the scale on every baked blade's height: height_floor_share..1.
	[[nodiscard]] double height_scale(double height_share);

	// pad around the chunk the bake reads: an exact edge blur needs 2 reaches, a root sits a tuft radius out
	inline constexpr int region_pad_px = 2 * blur_reach;
	static_assert(region_pad_px >= max_tuft_radius, "the bake must see every root a chunk's tufts can place");

	// sim.js hash(x, y, salt): deterministic, so a root never moves when another chunk bakes
	[[nodiscard]] double hash(std::int64_t x, std::int64_t y, std::int64_t salt);
	// FNV-1a of the map name, as sim.js mapSeed: the same map always gets the same clumps
	[[nodiscard]] std::int64_t map_seed_of(std::string_view map_name);
	// JavaScript Math.round: halves round up, never away from zero
	[[nodiscard]] double js_round(double value);

	[[nodiscard]] bake_output bake(const bake_input& input);

	// Displacement (user, 2026-10-24): blades near what stands in the grass bend away from it - pushed out and
	// flattened, full on it and fading smoothly to nothing at the reach's edge. An entity presses from the pixels it
	// touches the ground with (press_shape), reaching press_reach_scale times its own half width and press_front_px
	// further toward the viewer; a placed object from its footprint tiles, reaching look.object_reach past them (and
	// object_front_share of that toward the viewer) but pushing as hard as the band below. The press itself runs on the
	// GPU (grass_compute.hlsl prepare, keep in step).
	// the reach is half again the shape (user, 2026-10-24: "50% more around the pixels ... a more tightly displacement")
	inline constexpr double press_reach_scale = 1.5;
	// the share of a shape's half width a press reaches past its pixels
	inline constexpr double press_dilation_share = press_reach_scale - 1.0;
	// a shape too narrow to measure still presses this far past its pixels
	inline constexpr double min_press_reach_px = 1.0;
	// an object's push at its footprint: half a tile (user), scaled like a body's
	inline constexpr double object_press_band_px = press_reach_scale * tile_px / 2.0;
	// toward the viewer a press reaches this much further, so the blades rooted in front bend round the feet (user,
	// 2026-10-24). HB-0827: held at the old blade cap, so taller grass never widens the press
	inline constexpr double press_front_px = legacy_blade_cap_px;
	// an object's toward-viewer extra, as a share of its reach: a body's ratio of the two
	inline constexpr double object_front_share = press_front_px / object_press_band_px;
	// the most an object's press reaches past its footprint, a share of the tile (grass_tiles look.object_reach's top)
	inline constexpr double object_reach_max_share = 0.10;
	// HB-0808: grass rooted up to this far inside an object's lower edge still draws in front of it (user, 2026-10-31:
	// "Do 10px, then we can adjust down as needed"), scaled per root by a world-seeded noise (grass_blades.hlsl)
	inline constexpr double intrusion_depth_px = 10.0;
	// the noise's cell, world px: about the spacing of the tufts along an edge
	inline constexpr double intrusion_noise_cell_px = 12.0;
	// the share of an edge carrying a tuft; the rest keeps its clean edge
	inline constexpr double intrusion_tuft_share = 0.4;
	// a fully pressed blade keeps this share of its height, so trodden grass still reads as grass
	inline constexpr double pressed_height_keep = 0.4;
	// a press never carries a blade's tip further than this from its root (and the view's reach allows for it)
	inline constexpr double max_press_px = tile_px / 2.0;

	// A ground-contact shape made into a press field: per pixel around it, how hard and which way a blade rooted there
	// bends (built once per shape, press_shape_of). Coordinates are relative to the body's draw anchor.
	struct press_shape
	{
		int left = 0;
		int top = 0;
		int width = 0;
		int height = 0;
		std::vector<float> strength; // width x height, 0..1
		std::vector<float> push;     // width x height, the tip's sideways push in px
	};
	// `mask` is mask_width x mask_height at (mask_left, mask_top) from the anchor, 1 = touching; `centre_x` is the
	// anchor's centre column, the way out for a root on the shape itself. A two-pass distance transform (HB-0748):
	// linear in the padded cells, where the brute force scanned every edge pixel per cell. It stays on the main thread
	// (HB-0748, PM decision): the largest creature's corpse costs 1.6 ms Release, once per kind and direction.
	[[nodiscard]] press_shape press_shape_of(std::span<const std::uint8_t> mask, int mask_left, int mask_top, int mask_width,
	                                         int mask_height, int centre_x);
#ifdef DEF_CLAUDE_TESTING
	// The pre-HB-0748 brute force, kept as the reference press_bench checks press_shape_of against. Edge pixels
	// counted into `edge_count` when given.
	[[nodiscard]] press_shape press_shape_of_reference(std::span<const std::uint8_t> mask, int mask_left, int mask_top,
	                                                   int mask_width, int mask_height, int centre_x,
	                                                   std::size_t* edge_count = nullptr);
#endif

	// One body pressing the grass this frame: its draw anchor (world px), its press field and how far it is eased in.
	struct presser
	{
		double x = 0.0;
		double y = 0.0;
		const press_shape* shape = nullptr;
		double strength = 1.0;
	};

	// Per map tile flags, this frame. A blocked tile grows no roots (sim.js: an object's footprint); a pressing one
	// bends the blades on it and around it (any placed object's footprint, trees included).
	inline constexpr std::uint8_t tile_blocks_roots = 1;
	inline constexpr std::uint8_t tile_presses = 2;
	// HB-0808: a blocked tile on an object's front row still grows the roots in its bottom intrusion_depth_px
	// (grass_compute.hlsl root_blocked), so grass can reach in over the object's lower edge
	inline constexpr std::uint8_t tile_front_row = 4;

	// One pressing map tile, by its tile coordinates.
	struct pressing_tile
	{
		int x = 0;
		int y = 0;
	};
	// an object's press reaches this many tiles from its footprint tile (the far side: reach + front + a spilled root)
	inline constexpr int press_tile_reach = 1;
	inline constexpr std::size_t pressing_tiles_max = (2 * press_tile_reach + 1) * (2 * press_tile_reach + 1);

	// a blade reaches this far from its cell: sideways by its sway, a tuft radius and a press, up by its height
	inline constexpr int reach_side_px = max_sway_px + max_tuft_radius + static_cast<int>(max_press_px);
	inline constexpr int reach_up_px = max_blade_px + max_tuft_radius;
	inline constexpr int reach_down_px = max_tuft_radius;

	// HB-0747: the GPU's blade texel holds a tip's x offset from its root in 7 bits (grass_compute.hlsl offset_bias), so
	// the look's sway and gust are held at load (grass_tiles::read_look) and a baked lean in gpu_blade_of, which keeps the
	// farthest tip inside it (the sway bound is checked against max_sway_px in grass_bake.cpp)
	inline constexpr double max_pass_sway = 2.5;      // a pass's "sway" (the shipped look's largest is 2.0)
	inline constexpr double max_look_gust = 0.75;     // the globals' "gust" (shipped 0.5)
	inline constexpr double max_baked_lean_px = 8.0;  // a blade's own lean (the shipped look's peaks near 4.4)
	inline constexpr int blade_offset_bias_px = 64;   // grass_compute.hlsl offset_bias: offsets -64..63
	static_assert(max_baked_lean_px + max_press_px + max_sway_px < blade_offset_bias_px,
	              "a blade tip could leave the texel's 7-bit x offset");

	// the most entities one tile's blades test; a crowd beyond it on one tile presses as its first few
	inline constexpr std::size_t max_pressers_per_tile = 16;

	// a root spills at most a tuft radius out of its cell, so the cell's 3x3 holds every tile whose press reaches it
	static_assert(max_tuft_radius + object_reach_max_share * tile_px * (1.0 + object_front_share)
	                  <= press_tile_reach * tile_px,
	              "an object's press beyond press_tile_reach could reach a root");
	// the pressing tiles within press_tile_reach of (tile_x, tile_y), into `out`; how many
	std::size_t pressing_tiles_near(std::span<const std::uint8_t> flags, int map_width_tiles, int map_height_tiles,
	                                int tile_x, int tile_y, std::array<pressing_tile, pressing_tiles_max>& out);

	// One baked chunk's blades of the cell at (cell_x, cell_y) inside it.
	[[nodiscard]] std::span<const blade> cell_blades(std::span<const blade> blades,
	                                                 const std::array<std::uint32_t, chunk_cells + 1>& cell_start,
	                                                 int cell_x, int cell_y);

	// The per-bake state: the mound and bald fields filled lazily per pixel (the same numbers sim.js caches per cell).
	class chunk_baker
	{
	public:
		explicit chunk_baker(const bake_input& input);
		[[nodiscard]] bake_output run();

	private:
		// HB-0822: one mound candidate of the pass's jittered grid, hashed once per bake rather than per pixel
		struct mound_site
		{
			double x = 0.0;
			double y = 0.0;
			double radius = 0.0;
		};
		// the pass's mound grid over the region and the candidates round it (mound_at's search)
		struct mound_grid
		{
			double r0 = 0.0;
			double cell = 0.0;
			std::int64_t reach = 0;      // candidate cells each side of a pixel's own
			std::int64_t first_x = 0;    // the table's first grid cell
			std::int64_t first_y = 0;
			std::int64_t columns = 0;
			std::int64_t rows = 0;
			std::vector<mound_site> sites; // columns x rows, row-major
		};
		struct field
		{
			const pass_params* pass = nullptr;
			std::int64_t salt = 0;
			bool mounds = false;
			bool bald = false;
			bool connected = false; // bald from build_connected over the chunk, never per pixel
			float bald_threshold = 0.0f;
			mound_grid grid;
			std::vector<std::uint8_t> ready;
			std::vector<double> dome;  // mound value at the pixel
			std::vector<double> lean;  // outward lean share at the pixel
			std::vector<double> grow;  // 1 grass .. 0 bald
			std::vector<double> near;  // how near a bald point is to its edge
		};
		struct mound
		{
			double value = 0.0;
			double centre_x = 0.0;
			double centre_y = 0.0;
			double radius = 0.0;
		};
		// a noise-mode pass's bald threshold, the same for every chunk of a look and map (bald_threshold)
		struct threshold_entry
		{
			double coverage = 0.0;
			double size = 0.0;
			std::int64_t seed = 0;
			float value = 0.0f;
		};
		struct bald_value
		{
			double grow = 1.0;
			double near = 0.0;
		};
		// build_connected's heap entry (stale ones are skipped when popped) and one of its eight neighbour steps
		struct label_entry
		{
			double label = 0.0;
			std::int32_t at = 0;
		};
		struct neighbour_step
		{
			int dx = 0;
			int dy = 0;
			double cost = 0.0;
		};
		// build_connected's buffers, one set per worker thread and kept between bakes, so a bake allocates only when
		// its window outgrows the largest that worker has seen; a window past connected_keep_bytes is freed after its
		// bake (HB-0822), so a big bald size never pins its peak on every worker
		struct connected_scratch
		{
			std::vector<double> label;
			std::vector<std::uint8_t> open;
			std::vector<label_entry> heap;
		};
		// HB-0822: one cell's blades as made, its first `count` entries in use. Written by index: a push_back in Debug
		// locks the checked iterators' one mutex, which every bake thread shares.
		struct blade_list
		{
			std::vector<blade> store;
			std::size_t count = 0;
			void add(const blade& made);
		};
		// HB-0822: the rest of a bake's buffers, also one set per worker thread and kept between bakes, so a warm bake
		// allocates nothing but its output
		struct bake_scratch
		{
			std::vector<field> fields;       // one per pass
			std::vector<double> interior;    // the blurred mask over the region
			std::vector<float> blur_source;  // blur_interior's passes
			std::vector<float> blur_across;
			std::vector<float> blur_out;
			std::vector<double> blur_column;
			blade_list cell_blades;          // one cell's blades before their order
			std::vector<std::uint64_t> order; // their sort keys (back to front, then made order)
			std::vector<threshold_entry> thresholds;
			std::size_t blades_most = 0;     // the most blades one bake has made on this thread: the output's reservation
		};
		[[nodiscard]] static bake_scratch& thread_scratch();

		[[nodiscard]] std::uint8_t mask_at(int world_x, int world_y) const; // pixel_bare outside the region
		[[nodiscard]] int region_index(int world_x, int world_y) const;
		void blur_interior();
		// one field per pass, the connected bald ones built over the chunk
		void make_fields();
		// a field index for a region pixel, its values filled first
		void fill_field(field& target, int world_x, int world_y);
		// sim.js buildConnected over the chunk: one multi-source Dijkstra through the pass's open pixels, bounded by
		// its reach round the chunk
		void build_connected(field& target);
		// the window's open pixels for a pass into `open`: its mask class and no footprint tile (from the halo)
		void open_pixels(bool dense_only, int left, int top, int width, int height,
		                 std::vector<std::uint8_t>& open) const;
		[[nodiscard]] bool root_allowed(int world_x, int world_y, bool dense_only) const;
		void bake_pass(blade_list& out, int cell_x, int cell_y, field& fields);
		void bake_ground_tint(bake_output& out);

		[[nodiscard]] static double value_noise(double x, double y, std::int64_t seed);
		[[nodiscard]] static double clump_at(double world_x, double world_y, double size, std::int64_t seed);
		// sim.js meadowAt: -1 short / sparse .. +1 tall / full, a slow field a few tiles across
		[[nodiscard]] static double meadow_at(double world_x, double world_y, double size, std::int64_t seed);
		[[nodiscard]] static double dome_profile(double t, double shape);
		// the pass's mound candidates round the region into `grid`, each hashed once
		void build_mound_grid(field& target) const;
		[[nodiscard]] static mound_site mound_site_of(std::int64_t cell_x, std::int64_t cell_y, const mound_grid& grid,
		                                              const pass_params& pass, std::int64_t seed);
		[[nodiscard]] static mound mound_at(double world_x, double world_y, const field& target);
		[[nodiscard]] static double bald_noise(double world_x, double world_y, double size, std::int64_t seed);
		[[nodiscard]] static float bald_threshold(double coverage, double size, std::int64_t seed);
		// bald_threshold, kept per thread: it depends only on the look and map, never the chunk
		[[nodiscard]] float bald_threshold_cached(double coverage, double size, std::int64_t seed);
		[[nodiscard]] static bald_value bald_at(double world_x, double world_y, const pass_params& pass,
		                                        std::int64_t seed, float threshold);

		const bake_input& m_input;
		bake_scratch& m_scratch;          // this thread's (a bake runs on one thread start to finish)
		std::vector<double>& m_interior;  // the blurred mask over the region
		std::vector<field>& m_fields;     // one per pass
	};

}
