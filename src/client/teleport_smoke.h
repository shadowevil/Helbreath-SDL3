#pragma once

#include "renderer.h"

#include "shared/game/pathfinding.h" // tile_coord
#include "shared/game/tile_geometry.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace hb::client
{

	class asset_archives;
	class light_controller;

	// The look over teleport tiles (HB-0348): a soft glowing patch, a faint haze, and motes that bloom on the ground
	// and float away. The game never shows its tile grid, so neither does this: each tile contributes a ROUND soft
	// falloff whose edge is domain-warped by noise, so a group reads as an organic patch, never a square. The fields
	// rebuild only when the teleport set changes; slow drifting shader noise then eats and gives back the glow's rim
	// and moves bright patches through it, so the patch breathes like light through mist. Each mote is born at a spot inside a tile, grows in on the ground
	// (its brightest stage, with a drawn bloom and a night light beneath it), then rises and dims until it is gone.
	class teleport_smoke
	{
	public:
		// the .hba data entry (general.hba) the tuning is read from
		static constexpr std::string_view data_entry = "data/teleport_smoke.json";

		// Reads the tuning. A missing or broken file keeps the defaults and logs why; it never fails the caller.
		void load(const asset_archives& archives);

		// The teleport set changed: the fields rebuild on the next draw.
		void invalidate()
		{
			m_dirty = true;
		}

		[[nodiscard]] bool needs_rebuild() const
		{
			return m_dirty;
		}

		// Rebuilds the fields from the current teleport tiles; a group whose tiles did not change keeps its textures.
		void rebuild(renderer& target, std::span<const hb::shared::game::tile_coord> tiles);

		// Advances the clocks and the motes by real seconds. The view (draw = origin + world px) decides which groups
		// spawn.
		void advance(double seconds, int origin_x, int origin_y, int view_width, int view_height);

		// The ground pass, beneath every object and character: the haze, the drawn glow and the motes' blooms.
		void draw_ground(renderer& target, int origin_x, int origin_y, int view_width, int view_height);

		// Each live mote's ground light, declared to the frame's light list.
		void gather_lights(light_controller& lights, int origin_x, int origin_y, int view_width, int view_height);

		// The patch's own light, added into the light layer (between begin_light_layer and end_light_layer).
		void draw_light_glow(renderer& target, int origin_x, int origin_y, int view_width, int view_height);

		// The motes themselves, additively over the lit world (after the light layer, so night cannot dim them).
		void draw_motes(renderer& target, int origin_x, int origin_y, int view_width, int view_height);

		// --- read-outs for the agent probe ---
		[[nodiscard]] bool enabled() const
		{
			return m_tuning.enabled;
		}

		[[nodiscard]] std::size_t group_count() const
		{
			return m_groups.size();
		}

		[[nodiscard]] std::size_t tile_count() const;

		[[nodiscard]] std::size_t groups_drawn() const
		{
			return m_groups_drawn;
		}

		[[nodiscard]] bool shader_drawn() const
		{
			return m_shader_drawn;
		}

		[[nodiscard]] std::size_t mote_count() const
		{
			return m_motes.size();
		}

		[[nodiscard]] std::size_t motes_drawn() const
		{
			return m_motes_drawn;
		}

		[[nodiscard]] std::size_t blooms_drawn() const
		{
			return m_blooms_drawn;
		}

		[[nodiscard]] std::size_t lights_declared() const
		{
			return m_lights_declared;
		}

		[[nodiscard]] std::size_t glows_drawn() const
		{
			return m_glows_drawn;
		}

	private:
		// The data file's values; every one has a default, so an absent file still draws sensibly.
		struct tuning
		{
			bool enabled = true;
			color tint{159, 208, 255, 255};       // motes, blooms, lights and glow; the haze mixes it toward mist
			double edge_warp_tiles = 0.3;         // how far noise pushes the haze's and glow's edges about
			double haze_strength = 0.22;          // the haze's alpha where it is whole (0 = no haze)
			double haze_spill_tiles = 0.5;        // how far the haze softens out past a tile
			double haze_noise = 0.35;             // how far the drifting noise mottles the haze (0 = flat)
			double haze_drift_speed = 9.0;        // world px per second the haze noise moves
			double haze_drift_degrees = 290.0;    // 0 = east, clockwise on screen: the default drifts north
			double haze_noise_tiles = 1.25;       // the haze noise's feature size
			double tile_glow_spill_tiles = 0.9;   // how far the glow spills out past a tile
			double tile_glow_emissive = 0.2;      // the glow DRAWN on the ground, which shows by day (0 = none)
			double tile_glow_strength = 0.35;     // the glow's light at night (0 = none)
			double tile_glow_motion_speed = 5.0;  // world px per second the glow's noise drifts and evolves
			double tile_glow_edge_motion = 0.5;   // how much of the glow's rim the moving noise eats and gives back
			double tile_glow_shimmer = 0.5;       // how strongly bright patches wander inside the glow (0 = even)
			double tile_glow_noise_tiles = 1.5;   // the glow noise's feature size
			double mote_density = 0.3;            // motes born per tile per second
			double mote_peak_brightness = 1.0;    // a mote's brightness at the end of its ground stage
			double mote_ground_seconds = 1.2;     // the stationary bloom, growing in from nothing
			double mote_rise_seconds = 3.0;       // the climb, dimming to nothing
			double mote_rise_height = 22.0;       // world px a mote climbs
			double mote_bloom_radius = 12.0;      // world px: the soft round bloom on the ground beneath a mote
			double mote_bloom_strength = 0.5;     // the bloom's alpha at a mote's peak
			double light_strength = 1.0;          // the motes' night ground light (0 = none)
			double speed = 1.0;                   // the motes' clock (1 = as designed)
			double max_motes = 160.0;             // the live cap, whatever the density
		};

		// Tiles whose patches overlap, with their two field textures and their spawn credit.
		struct field_group
		{
			std::vector<std::uint32_t> keys; // the tiles, sorted: the identity a rebuild reuses textures by
			int world_x = 0;                 // the fields' top-left in world px
			int world_y = 0;
			int texels_wide = 0;
			int texels_high = 0;
			std::unique_ptr<texture> haze;   // alpha = the haze's density
			std::unique_ptr<texture> glow;   // alpha = the glow's density (spills further)
			double spawn_credit = 0.0;       // fractional motes owed to this group
		};

		// A two-layer noise lookup's position, in noise cells, each wrapped to the period.
		struct noise_drift
		{
			double broad_x = 0.0;
			double broad_y = 0.0;
			double fine_x = 0.0;
			double fine_y = 0.0;
		};

		// One mote: a ground stage, then a rise. Stationary until it rises.
		struct mote
		{
			std::uint32_t home = 0;     // the tile it was born in, which pulls its wander back
			double ground_x = 0.0;      // world px
			double ground_y = 0.0;
			double height = 0.0;        // world px above the ground point
			double velocity_x = 0.0;
			double velocity_y = 0.0;
			double age = 0.0;
			double ground_time = 0.0;   // seconds of the ground stage
			double rise_time = 0.0;     // seconds of the rise
			double rise_height = 0.0;   // world px
			double phase = 0.0;         // the twinkle's phase, radians
			double twinkle_rate = 0.0;  // radians per second
		};

		// A mote's look this instant, derived from its age.
		struct mote_state
		{
			double brightness = 0.0; // 0..peak: the sprite, the bloom and the light all scale by it
			double growth = 0.0;     // 0..1: grows in during the ground stage, then stays whole
			double rise = 0.0;       // 0..1 through the rise stage (0 while on the ground)
		};

		// The cost of one rebuild, logged at info (the derived-bake rule, ui-kit.md sect. 14).
		struct rebuild_cost
		{
			std::size_t built = 0;
			std::size_t reused = 0;
			std::size_t texels = 0;
		};

		// the fields' resolution: smooth functions sampled LINEAR, so a few texels per tile are plenty
		static constexpr int texels_per_tile = 8;
		static constexpr int texel_pixels = hb::shared::game::tile_pixels / texels_per_tile;
		static constexpr double tile_centre = 0.5;    // a tile's centre in tile units
		static constexpr double texel_centre = 0.5;   // a texel's sample point in texel units
		static constexpr double unit_midpoint = 0.5;  // random_unit's and a sine wave's 0..1 midpoint
		static constexpr int rgba_channels = 4;
		static constexpr std::uint8_t channel_full = 255;
		// each tile's core: a disc a little wider than the inscribed one, so a 2x2 block has no dip at its middle
		static constexpr double tile_core_radius = 0.6;
		// the edge noise: features this many tiles across, a second octave at twice the frequency
		static constexpr double edge_noise_tiles = 0.8;
		static constexpr double edge_noise_octave = 2.0;
		static constexpr double edge_noise_octave_weight = 0.35;
		// the glow is uneven too: its density dips by up to this much where the noise is low
		static constexpr double glow_mottle_depth = 0.3;
		// offsets that make the warp's x, warp's y and mottle independent noise fields
		static constexpr double noise_offset_y = 37.0;
		static constexpr double noise_offset_mottle = 71.0;
		// the haze colour: the mote colour mixed this far toward a pale mist, so the ground haze reads as air
		static constexpr color haze_mist{200, 200, 210, 255};
		static constexpr double haze_mist_mix = 0.5;
		// the noise repeats every this many broad cells; the drift wraps at it, so the clock never loses precision
		static constexpr double noise_period_cells = 64.0;
		// the fine noise layer: this many cells per broad cell, drifting this much faster and this far off heading
		static constexpr double fine_layer_scale = 1.7;
		static constexpr double fine_layer_speed = 1.6;
		static constexpr double fine_layer_turn_degrees = 55.0;
		// the shader-less haze: breathing over a slow period so it never sits dead still
		static constexpr double fallback_breath_depth = 0.25;
		static constexpr double fallback_breath_seconds = 4.0;
		// the glow's noise drifts this far off the haze's heading, so the two never move as one sheet
		static constexpr double glow_heading_turn_degrees = 140.0;
		// clamps that keep a hand-edited data file from producing a degenerate field or swarm
		static constexpr double min_spill_tiles = 0.05;
		static constexpr double max_spill_tiles = 3.0;
		static constexpr double max_warp_tiles = 1.0;
		static constexpr double min_noise_tiles = 0.25;
		static constexpr double max_mote_cap = 1000.0;
		static constexpr double min_stage_seconds = 0.1;
		static constexpr double degrees_per_half_turn = 180.0;
		static constexpr double full_turn_radians = 6.283185307179586;
		// a hitch never advances the motes further than this in one step, so a stall cannot burst-spawn a swarm
		static constexpr double max_step_seconds = 0.1;
		// a tile key: x in the high half, y in the low 16 bits (tiles fit in 16 bits)
		static constexpr int key_y_bits = 16;
		static constexpr std::uint32_t key_y_mask = 0xffffu;

		// --- the motes ---
		static constexpr double mote_spawn_inset = 0.1;        // spawn inside the tile, off its very edge
		static constexpr double mote_spawn_inset_y = 0.15;     // a little lower than centred: the tile's floor
		static constexpr double mote_spawn_span = 0.8;         // tile fraction a spawn can land across
		static constexpr double mote_stage_jitter = 0.25;      // each stage's length varies by up to this share
		static constexpr double mote_height_jitter = 0.3;      // and the climb by this share
		static constexpr double mote_twinkle_depth = 0.15;     // a gentle shimmer on top of the lifecycle
		static constexpr double mote_twinkle_rate_min = 1.5;   // radians per second
		static constexpr double mote_twinkle_rate_span = 2.5;
		static constexpr double mote_jitter_x = 48.0;          // the rise's wander, world px per second squared
		static constexpr double mote_jitter_y = 32.0;
		static constexpr double mote_damping_per_60th = 0.96;  // velocity kept per 1/60 s
		static constexpr double mote_damping_rate = 60.0;      // the 60 in "per 1/60 s"
		static constexpr double mote_home_pull = 0.6;          // per second, toward the home tile's centre
		static constexpr double mote_bloom_rise_fade = 0.6;    // the bloom loses this share more as the mote climbs
		static constexpr double mote_bloom_aspect = 0.75;      // the bloom lies on the ground: foreshortened
		static constexpr double mote_bloom_min_scale = 0.4;    // a newborn bloom starts at this share of its size
		static constexpr double mote_glow_radius = 7.2;        // world px: the mote's soft glow
		static constexpr double mote_glow_alpha = 0.8;
		static constexpr double mote_core_radius = 1.6;        // world px: the bright point
		static constexpr color mote_core_color{255, 255, 240, 255};
		static constexpr double mote_light_radius = 27.0;      // world px of ground light at height 0
		static constexpr double mote_light_shrink = 0.24;      // the pool narrows this much per px of height
		static constexpr double mote_light_shrink_max = 11.0;
		static constexpr double mote_light_aspect = 0.75;      // the pool's short (screen y) axis
		static constexpr double mote_light_gain = 0.6;         // light intensity at full brightness, strength 1
		static constexpr double mote_light_floor = 0.05;       // dimmer than this and a mote declares no light
		static constexpr double mote_cull_margin = 48.0;       // world px past the view a mote still counts
		static constexpr int mote_glow_texture_size = 64;
		static constexpr double mote_glow_falloff_power = 1.0; // a straight taper, like a painted radial gradient
		static constexpr int mote_core_texture_size = 16;
		static constexpr double mote_core_plateau = 0.45;      // the core is a solid point with a short skirt
		static constexpr double mote_bloom_falloff_power = 2.0; // the bloom fades softer at its rim than the glow

		// How far a tile's patch reaches from its centre, at the wider of the two spills, in tiles.
		[[nodiscard]] double patch_reach_tiles() const;
		// The tiles grouped by patch overlap (union-find on centre distance).
		[[nodiscard]] std::vector<std::vector<std::uint32_t>> group_tiles(
			std::span<const hb::shared::game::tile_coord> tiles) const;
		// One group's haze and glow fields, uploaded; false when a texture could not be made.
		[[nodiscard]] bool build_fields(renderer& target, field_group& group) const;
		// Whether a group's fields reach into the view (draw = origin + world px), with a margin.
		[[nodiscard]] bool group_in_view(const field_group& group, int origin_x, int origin_y, int view_width,
		                                 int view_height, int margin) const;
		// The groups' glow field drawn additively at one tint; returns how many drew.
		std::size_t draw_glow_fields(renderer& target, int origin_x, int origin_y, int view_width, int view_height,
		                             const color& tint) const;
		void draw_haze(renderer& target, int origin_x, int origin_y, int view_width, int view_height);
		void draw_blooms(renderer& target, int origin_x, int origin_y, int view_width, int view_height);
		void ensure_sprites(renderer& target);
		void spawn_mote(const field_group& group);
		[[nodiscard]] mote_state state_of(const mote& firefly) const;
		// Moves a two-layer noise lookup on by one step (the lookup moves AGAINST the heading).
		static void advance_drift(noise_drift& drift, double speed_pixels, double heading_degrees, double cell_tiles,
		                          double step);
		// The shader's parameters for one noise field this frame.
		[[nodiscard]] static smoke_noise noise_for(const noise_drift& drift, double cell_tiles, double contrast,
		                                           double erosion, int origin_x, int origin_y);
		// The shader-less fallback's slow breath: 1 at the top, down by fallback_breath_depth.
		[[nodiscard]] double fallback_breath() const;
		// A uniform random number in [0, 1), from the member xorshift (no allocation, no global state).
		[[nodiscard]] double random_unit();
		// A value in [-spread, spread] around 1: one stage's random length factor.
		[[nodiscard]] double random_factor(double spread);
		[[nodiscard]] bool on_screen(double x, double y, int view_width, int view_height) const;

		[[nodiscard]] static std::uint32_t tile_key(int x, int y);
		[[nodiscard]] static int key_x(std::uint32_t key);
		[[nodiscard]] static int key_y(std::uint32_t key);

		tuning m_tuning{};
		std::vector<field_group> m_groups;
		std::vector<const field_group*> m_visible; // this frame's culled groups; kept so a frame allocates nothing
		std::vector<mote> m_motes;                 // reserved to the cap at load: swap-removed, never reallocated
		std::unique_ptr<texture> m_mote_glow;      // the mote's soft glow, made on the first draw
		std::unique_ptr<texture> m_mote_core;      // the bright point, likewise
		std::unique_ptr<texture> m_mote_bloom;     // the ground bloom, likewise
		bool m_dirty = true;
		double m_clock_seconds = 0.0;  // the shader-less fallback's breathing clock, wrapped to its period
		noise_drift m_haze_drift{};
		noise_drift m_glow_drift{};
		std::uint32_t m_random = 0x9e3779b9u; // xorshift state; any non-zero seed
		std::size_t m_groups_drawn = 0;
		std::size_t m_motes_drawn = 0;
		std::size_t m_blooms_drawn = 0;
		std::size_t m_lights_declared = 0;
		std::size_t m_glows_drawn = 0;
		bool m_shader_drawn = false;
	};

} // namespace hb::client
