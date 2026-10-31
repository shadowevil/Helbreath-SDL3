#pragma once

#include "renderer.h"
#include "world_colors.h"

#include "shared/game/pathfinding.h" // tile_coord
#include "shared/game/tile_geometry.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	class asset_archives;
	class light_controller;

	// A large object's front tile row per tile column - the walk-behind columns (HB-0341). HB-0355: the ONE per-tile
	// depth comparison, shared by the smoke and the draw sort: a tile on or in front of its column's front row draws
	// over the object.
	struct object_front_rows
	{
		int first_tile_x = 0;          // the world tile x of column 0
		int anchor_row = 0;            // the object's tile row; a column's front row is this plus its offset
		std::span<const int> front_dy; // per column, the front-most footprint row's offset from the anchor

		// The front row of the column over `tile_x`, clamped to the columns the object has (the stamp's rule).
		[[nodiscard]] int front_row_at(int tile_x) const
		{
			if (front_dy.empty())
			{
				return anchor_row;
			}
			const auto last = static_cast<int>(front_dy.size()) - 1;
			return anchor_row + front_dy[static_cast<std::size_t>(std::clamp(tile_x - first_tile_x, 0, last))];
		}

		// Whether the tile draws over the object; a tie with the front row goes in front.
		[[nodiscard]] bool in_front(int tile_x, int tile_y) const
		{
			return tile_y >= front_row_at(tile_x);
		}
	};

	// The look over teleport tiles (HB-0348): motes that bloom on the ground and float away. A patch loaded with a
	// named section (the Teleport aim patch, HB-0411) also wears a soft glowing patch and a faint haze; the teleport
	// pads and map transitions do not - they draw the motes, their blooms and their light only.
	// The game never shows its tile grid, so neither does the patch: each tile contributes a ROUND soft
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
		// With a `section` (HB-0411: "aim_patch"), that object in the same file then overrides the keys it names, and
		// is the only place the haze and glow keys are read from: a patch without a section has no fields.
		void load(const asset_archives& archives, std::string_view section = {});

		// The mist's colour (motes, blooms, lights, glow; the haze mixes it toward mist) and a 0..1 multiplier on
		// every alpha and light it draws - the aim patch's red and its fade-out (HB-0411).
		void set_tint(const color& tint)
		{
			m_tuning.tint = tint;
		}

		[[nodiscard]] const color& tint() const
		{
			return m_tuning.tint;
		}

		// A number / an [r, g, b] from a tuning object, or the value untouched when absent; a wrong type keeps it and
		// says so. Public so the aim patch reads its own keys from the same file the same way.
		static void read_number(const nlohmann::json& document, std::string_view key, double& value);
		static void read_color(const nlohmann::json& document, std::string_view key, color& value);

		// The named section's object from the last load (null when none), for keys only its owner understands.
		[[nodiscard]] const nlohmann::json& section() const
		{
			return m_section;
		}

		// For a patch that is always one tile and moves about (the aim patch): a rebuild that only moves that tile
		// slides the baked fields to it instead of baking again. Every position then shows the same organic outline.
		void set_translate_single_tile(bool translate)
		{
			m_translate_single_tile = translate;
		}

		void set_opacity(double opacity)
		{
			m_opacity = std::clamp(opacity, 0.0, 1.0);
		}

		// The teleport set changed: the fields rebuild on the next draw.
		void invalidate()
		{
			m_dirty = true;
		}

		// Drops every tile and mote at once, with no renderer needed (the aim patch hiding, HB-0411).
		// A single-tile translating patch parks its baked field instead, for the next show to slide into place.
		void clear()
		{
			if (m_translate_single_tile && m_groups.size() == 1)
			{
				m_parked = std::move(m_groups);
			}
			m_groups.clear();
			m_motes.clear();
			m_dirty = false;
		}

		// HB-0810: the pointer is on this pad (or ground that snaps to it): the cluster holding it spawns motes at
		// hover_spawn_multiplier times its rate. Off clears it.
		void set_hovered_tile(bool hovered, int x, int y)
		{
			m_hover_active = hovered;
			m_hover_key = hovered ? tile_key(x, y) : 0;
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

		// The ground pass, beneath every object and character: the haze and drawn glow (a sectioned patch only) and the
		// motes' blooms. HB-0747: with a `depth` (open), drawn after the grass, kept off every pixel that stamp holds.
		void draw_ground(renderer& target, int origin_x, int origin_y, int view_width, int view_height,
		                 const ground_depth* depth = nullptr);

		// HB-0355: the same three again, straight after one large object, over that object's own pixels (`depth`,
		// over_art) - only the tiles on or in front of the object's front row in their own column, so depth is per
		// source tile. Draws nothing when the object's art reaches no such tile, or the mask cannot run.
		void draw_over_art(renderer& target, int origin_x, int origin_y, int view_width, int view_height,
		                   const ground_depth& depth, const object_front_rows& front);

		// Each live mote's ground light, declared to the frame's light list.
		void gather_lights(light_controller& lights, int origin_x, int origin_y, int view_width, int view_height);

		// The patch's own light, added into the light layer (between begin_light_layer and end_light_layer). With a
		// `depth` (open) it lights only ground no large object stands on; each object then takes draw_light_glow_over.
		void draw_light_glow(renderer& target, int origin_x, int origin_y, int view_width, int view_height,
		                     const ground_depth* depth);
		// The light of the tiles in front of one large object, over that object's own pixels (HB-0355).
		void draw_light_glow_over(renderer& target, int origin_x, int origin_y, int view_width, int view_height,
		                          const ground_depth& depth, const object_front_rows& front);

		// The motes themselves, additively over the lit world (after the light layer, so night cannot dim them).
		void draw_motes(renderer& target, int origin_x, int origin_y, int view_width, int view_height);

		// --- read-outs for the agent probe ---
		[[nodiscard]] bool enabled() const
		{
			return m_tuning.enabled;
		}

		[[nodiscard]] double opacity() const
		{
			return m_opacity;
		}

		// microseconds the last rebuild took, the per-snap cost of the aim patch (HB-0411)
		[[nodiscard]] double last_rebuild_microseconds() const
		{
			return m_last_rebuild_microseconds;
		}

		[[nodiscard]] std::size_t groups_drawn() const
		{
			return m_groups_drawn;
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

		// large objects the smoke was repainted over this frame (HB-0355)
		[[nodiscard]] std::size_t repaints() const
		{
			return m_repaints;
		}

	private:
		// The data file's values; every one has a default, so an absent file still draws sensibly. The haze, glow and
		// edge keys are the field's: read for a sectioned patch only. A fieldless patch still groups its tiles by the
		// default reach below, so its motes spawn as they always did.
		struct tuning
		{
			bool enabled = true;
			color tint = world_colors::teleport_smoke_default; // motes, blooms, lights and glow; the haze mixes it toward mist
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

		// One group's fields baked from only the tiles in front of one large object (HB-0355): what shows over it.
		// Max-combined exactly as the whole group is, so where every tile counts it is the same. Objects that put the
		// same tiles in front share one.
		struct front_fields
		{
			std::vector<std::uint32_t> keys; // the tiles in front, sorted as the group's
			std::unique_ptr<texture> haze;
			std::unique_ptr<texture> glow;
		};

		// Tiles whose patches overlap, with their two field textures and their spawn credit.
		struct field_group
		{
			std::vector<std::uint32_t> keys; // the tiles, sorted: the identity a rebuild reuses textures by
			int world_x = 0;                 // the fields' top-left in world px
			int world_y = 0;
			int texels_wide = 0;
			int texels_high = 0;
			int bake_shift_x = 0;            // tiles the group has been slid from where its fields were baked (the
			int bake_shift_y = 0;            // noise is sampled there, so a slid group keeps its outline)
			std::unique_ptr<texture> haze;   // alpha = the haze's density
			std::unique_ptr<texture> glow;   // alpha = the glow's density (spills further)
			std::vector<front_fields> fronts; // per distinct front tile set, baked on first use (at most max_fronts)
			double spawn_credit = 0.0;       // fractional motes owed to this group
		};

		// A group this draw reaches, with the two fields it draws (the whole group, or one of its fronts).
		struct visible_field
		{
			const field_group* group = nullptr;
			const texture* haze = nullptr;
			const texture* glow = nullptr;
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

		// How one ground draw's shader scope opened.
		enum class scope_opened
		{
			plain,   // no shader: drawn as before
			shader,  // a shader is bound: closed with end_smoke
			refused, // an over-art draw that could not be tested: nothing is drawn
		};

		// the fields' resolution: smooth functions sampled LINEAR, so a few texels per tile are plenty
		static constexpr int texels_per_tile = 8;
		static constexpr int texel_pixels = hb::shared::game::tile_pixels / texels_per_tile;
		static constexpr double tile_centre = 0.5;    // a tile's centre in tile units
		static constexpr double texel_centre = 0.5;   // a texel's sample point in texel units
		static constexpr double unit_midpoint = 0.5;  // random_unit's and a sine wave's 0..1 midpoint
		static constexpr int rgba_channels = 4;
		// HB-0355: the most front-field pairs a group keeps; a view with more distinct objects over one group starts
		// the cache again rather than growing without bound
		static constexpr std::size_t max_fronts = 8;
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
		static constexpr color haze_mist = world_colors::teleport_haze_mist;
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
		// a hitch never advances the motes further than this in one step, so a stall cannot burst-spawn a swarm
		static constexpr double max_step_seconds = 0.1;
		// a tile key: x in the high half, y in the low 16 bits (tiles fit in 16 bits)
		static constexpr int key_y_bits = 16;
		static constexpr std::uint32_t key_y_mask = 0xffffu;

		// --- the motes ---
		static constexpr double hover_spawn_multiplier = 2.0;  // HB-0810: the hovered cluster's spawn rate, doubled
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
		static constexpr color mote_core_color = world_colors::teleport_mote_core;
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

		// A mote whose tile is gone goes with it (swap-remove: the order of motes means nothing).
		void drop_orphan_motes();
		// Reads every mote / light / colour key present in `document` over the current values.
		void read_tuning(const nlohmann::json& document);
		// Reads the field's keys (edge, haze, glow) likewise; a sectioned patch only.
		void read_field_tuning(const nlohmann::json& document);
		// Clamps a (possibly hand-edited) tuning into its safe ranges.
		void clamp_tuning();

		// How far a tile's patch reaches from its centre, at the wider of the two spills, in tiles.
		[[nodiscard]] double patch_reach_tiles() const;
		// The tiles grouped by patch overlap (union-find on centre distance).
		[[nodiscard]] std::vector<std::vector<std::uint32_t>> group_tiles(
			std::span<const hb::shared::game::tile_coord> tiles) const;
		// One group's haze and glow fields, uploaded; false when a texture could not be made.
		[[nodiscard]] bool build_fields(renderer& target, field_group& group) const;
		// HB-0355: the group's fields for exactly `keys` in front, baked the first time they are asked for (logs the
		// cost); null when they could not be made.
		[[nodiscard]] const front_fields* front_for(renderer& target, field_group& group,
		                                            std::span<const std::uint32_t> keys) const;
		// The two fields of `keys` (a group's tiles, or some of them) on the group's texel grid; false on failure.
		[[nodiscard]] bool bake_fields(renderer& target, const field_group& group, std::span<const std::uint32_t> keys,
		                               std::unique_ptr<texture>& haze, std::unique_ptr<texture>& glow) const;
		// Whether a group's fields reach into the view (draw = origin + world px), with a margin.
		[[nodiscard]] bool group_in_view(const field_group& group, int origin_x, int origin_y, int view_width,
		                                 int view_height, int margin) const;
		// Opens one ground draw's shader: the noise (null = a plain texture) under the depth test (null = untested).
		[[nodiscard]] static scope_opened open_scope(renderer& target, const smoke_noise* noise,
		                                             const ground_depth* depth);
		// Whether a draw-space rect reaches the owner's art; always true unless `depth` is an over-art draw.
		[[nodiscard]] static bool within_owner(const ground_depth* depth, const rect& area);
		[[nodiscard]] static rect group_rect(const field_group& group, int origin_x, int origin_y);
		// The groups this draw reaches (the view, and an over-art draw's owner), into m_visible, each with the fields
		// of its tiles in front of `front` (null = every tile).
		void cull_groups(renderer& target, int origin_x, int origin_y, int view_width, int view_height,
		                 const ground_depth* depth, const object_front_rows* front);
		// The culled groups' glow field drawn additively at one tint; returns how many drew.
		std::size_t draw_glow_fields(renderer& target, int origin_x, int origin_y, const color& tint,
		                             const ground_depth* depth) const;
		[[nodiscard]] std::size_t draw_haze(renderer& target, int origin_x, int origin_y, const ground_depth* depth) const;
		std::size_t draw_blooms(renderer& target, int origin_x, int origin_y, int view_width, int view_height,
		                        const ground_depth* depth, const object_front_rows* front) const;
		[[nodiscard]] color glow_tint(double strength) const;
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
		std::vector<field_group> m_parked;         // the translating patch's field while it is hidden
		std::vector<visible_field> m_visible;      // this draw's culled groups; kept so a frame allocates nothing
		std::vector<std::uint32_t> m_front_keys;   // one group's tiles in front of one object; likewise kept
		std::vector<mote> m_motes;                 // reserved to the cap at load: swap-removed, never reallocated
		std::unique_ptr<texture> m_mote_glow;      // the mote's soft glow, made on the first draw
		std::unique_ptr<texture> m_mote_core;      // the bright point, likewise
		std::unique_ptr<texture> m_mote_bloom;     // the ground bloom, likewise
		bool m_dirty = true;
		bool m_hover_active = false;      // HB-0810: m_hover_key is a pad under the pointer
		std::uint32_t m_hover_key = 0;
		bool m_translate_single_tile = false;
		bool m_fields = false;                   // haze and glow fields baked and drawn: a sectioned patch only
		nlohmann::json m_section;               // the last load's named section, or null
		double m_opacity = 1.0;                  // multiplies every alpha and light (HB-0411's fade)
		double m_last_rebuild_microseconds = 0.0;
		double m_clock_seconds = 0.0;  // the shader-less fallback's breathing clock, wrapped to its period
		noise_drift m_haze_drift{};
		noise_drift m_glow_drift{};
		std::uint32_t m_random = 0x9e3779b9u; // xorshift state; any non-zero seed
		std::size_t m_groups_drawn = 0;
		std::size_t m_motes_drawn = 0;
		std::size_t m_blooms_drawn = 0;
		std::size_t m_lights_declared = 0;
		std::size_t m_repaints = 0;
	};

} // namespace hb::client
