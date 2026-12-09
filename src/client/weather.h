#pragma once

#include "angles.h" // two_pi - the lightning scatter's bearing range
#include "camera.h" // world_point: the strike's channel is a world-space polyline
#include "renderer.h"
#include "world_colors.h"

#include "shared/game/sprite_sheet.h" // the flake atlas's frame table
#include "shared/util/rng.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace hb::client
{
	class asset_archives;

	// The client-side cloud + weather system, anchored to the MAP. The server owns WHAT the sky does, the
	// client HOW it looks (.claude/design/decisions/shadows/sky-and-weather.md).

	// The named sky tiers are ANCHORS on two continuous 0..1 levels the server slides between; level_of()
	// maps a tier to its anchor level.
	enum class cloud_density : std::uint8_t
	{
		clear,
		light,
		cloudy,
		dense,
	};
	inline constexpr int cloud_density_count = 4;
	inline constexpr std::array<double, cloud_density_count> cloud_anchor_levels{0.0, 0.33, 0.66, 1.0};

	enum class weather_type : std::uint8_t
	{
		none,
		drizzle,
		rainy,
		heavy_rain,
		thunderstorm,
	};
	inline constexpr int weather_type_count = 5;
	inline constexpr std::array<double, weather_type_count> weather_anchor_levels{0.0, 0.3, 0.55, 0.8, 1.0};

	[[nodiscard]] inline double level_of(cloud_density tier)
	{
		return cloud_anchor_levels[static_cast<std::size_t>(tier)];
	}
	[[nodiscard]] inline double level_of(weather_type tier)
	{
		return weather_anchor_levels[static_cast<std::size_t>(tier)];
	}

	// Answers "is this WORLD pixel over walkable ground?" - the screen owns the map, the weather only
	// asks. Rain streaks, splashes, and lightning centers keep to walkable tiles (never rooftops).
	using ground_probe = std::function<bool(float world_x, float world_y)>;

	// One row of tuning per weather type, interpolated between the anchor rows for in-between skies.
	struct weather_tuning
	{
		int drop_count = 0;
		float fall_speed = 0.0f;    // px/s of remaining-fall consumed (the wind shear adds the sideways part)
		float streak_length = 0.0f; // px of visible streak per drop
		float ripple_radius = 0.0f; // full-grown ripple radius, px
		int speck_count = 0;        // splash specks per impact
		double gloom = 0.0;         // how much this weather alone dims the ambient
	};

	// Cloud cover per density anchor: clusters per pattern tile and a puff shadow's darkness. There is no flat
	// dimming term: the puffs occlude where the clouds actually are (user).
	struct cloud_tuning
	{
		int cluster_count = 0; // per pattern tile (cloud_pattern_period squared of world)
		float shadow_alpha = 0.0f;
	};

	class weather_system
	{
	public:
		weather_system();

		// --- steering ---
		// The continuous sky levels (0..1 each); the tunings interpolate between the tier anchors.
		void set_levels(double clouds01, double weather01);
		// Tier convenience (capture hooks): jumps straight to the named anchors.
		void set(cloud_density clouds, weather_type weather)
		{
			set_levels(level_of(clouds), level_of(weather));
		}
		// The view SIZE the effects must fill (drop/cloud pool sizing; reseeds on change).
		void set_view(int view_width, int view_height);
		// The view's world-space top-left this frame; set before updating AND before drawing.
		void set_view_origin(double world_left, double world_top);
		// The day-night blend (1 = full day) for the subtle warm-by-day, blue-by-night shade tints (user spec).
		void set_day_strength(double day_strength);
		void update(double step_seconds, const ground_probe& walkable);

		// --- clouds and shafts ---
		// How a cloud is applied to the light buffer; the geometry is identical either way.
		enum class cloud_mode
		{
			// The original operator: alpha-blend a coloured shade, S * (1 - a) + T * a - occludes AND recolours.
			tint,
			// A real OCCLUDER: a multiplied shadow mask, S * (1 - a), with no colour of its own put back.
			occlude
		};
		// Cloud shadows into the light layer. `ground_offset_x/y` is where the shadow lands against its cloud,
		// worked out by the caller from the sun and the deck altitude (zero is right only at noon).
		void draw_cloud_shadows(renderer& target, cloud_mode mode = cloud_mode::tint,
		                        float ground_offset_x = 0.0f, float ground_offset_y = 0.0f);
		// How high the deck sits, world px: FINITE, so a shadow offsets with the sun and a shaft spreads.
		[[nodiscard]] static double cloud_altitude_pixels();
		// A MOON shaft's strength against a noon sun shaft - its own number, not the moon's shadow opacity.
		[[nodiscard]] static double moon_shaft_share();
		// SUN AND MOON SHAFTS through breaks in the deck, drawn ADDITIVELY over the composited world (scattering
		// seen in the air, not an emitter). Same ground offset as the shadows; `strength` is the sky's light.
		void draw_light_shafts(renderer& target, float ground_offset_x, float ground_offset_y, float strength);

		// --- snow (HB-0905) ---
		// Whether the precipitation falls as snow (the server's season): the drops become flakes, the splashes settle
		// marks. The level and the landing rule stay the rain's.
		void set_snowfall(bool falls);
		[[nodiscard]] bool snowing() const { return m_snowing; }
		// The Snow intensity setting, 0..1: scales the flake count (never below a quarter).
		void set_snow_intensity(double intensity01);
		// The light the flakes glint against: degrees toward the light (the ground snow's theta) and sun or moon.
		void set_snow_light(double theta_degrees, bool sun);
		// The flake atlas (general.hba), one attempt; until it loads no flake falls.
		void load_flake_art(renderer& target, const asset_archives& archives);

		// --- rain ---
		// Ground ripples + splash specks at TILE LEVEL, after the ground and before objects/entities.
		void draw_ground_splashes(renderer& target);
		// Whether draw_ground_splashes would draw anything (HB-0884: a caller skips its scope when not).
		[[nodiscard]] bool has_ground_splashes() const
		{
			return !m_ripples.empty() || !m_specks.empty() || !m_settles.empty();
		}
		// The falling streaks (or flakes), depth-sorted into the world pass by their impact tile (user spec): the
		// caller queues one per streak keyed by falling_streak_impact, sorts, then calls draw_falling_streak.
		[[nodiscard]] std::size_t falling_streak_count() const { return m_snowing ? m_flakes.size() : m_drops.size(); }
		// The WORLD impact point of streak `index` - the tile it falls onto, which is its sort key. False when there
		// is nothing to draw (a flake off the view this frame).
		[[nodiscard]] bool falling_streak_impact(std::size_t index, float& world_x, float& world_y) const;
		// Draws streak `index` - only its z-order changed, not how it looks.
		void draw_falling_streak(renderer& target, std::size_t index) const;

		// --- read-outs ---
		// How much the sky dims the ambient: STORM HAZE alone, not the cover (the puffs deliver that).
		[[nodiscard]] double ambient_gloom() const;

		// The running strike's live state (0 strength = none). The strike emits no light any more
		// (lighting-rework.md 1a); the ambient director reads its rising edge to schedule the thunder.
		struct flash_light
		{
			double world_x = 0.0;
			double world_y = 0.0;
			double radius_x = 0.0;
			double radius_y = 0.0;
			double strength = 0.0;
		};
		[[nodiscard]] flash_light current_flash_light() const;

		// THE STRIKE'S CHANNEL in world px, cloud end first, built ONCE per strike so it hangs rather than boils.
		// Geometry only: the caller declares it as a path emitter.
		[[nodiscard]] std::span<const world_point> strike_path() const { return m_strike_path; }

		[[nodiscard]] double clouds01() const { return m_clouds01; }
		[[nodiscard]] double weather01() const { return m_weather01; }
		// HB-0727: how hard it rains, 0 (dry) .. 1 (the thunderstorm's drop count); the drops on water follow it
		[[nodiscard]] float rain01() const
		{
			if (m_snowing)
			{
				return 0.0f; // snow lands on water without drops
			}
			return static_cast<float>(m_tuning.drop_count) / static_cast<float>(weather_tunings.back().drop_count);
		}

	private:
		struct drop
		{
			float impact_x = 0.0f; // the WORLD point this drop will strike
			float impact_y = 0.0f;
			float height = 0.0f; // remaining fall, px; the streak draws up-wind of the impact by this
			float speed_scale = 1.0f;
		};
		struct ripple
		{
			float x = 0.0f; // world px
			float y = 0.0f;
			float max_radius = 0.0f;
			double age_seconds = 0.0;
		};
		struct speck
		{
			float x = 0.0f; // world px
			float y = 0.0f;
			float velocity_x = 0.0f;
			float velocity_y = 0.0f;
			double age_seconds = 0.0;
		};
		// One puff of a cluster: offset from the cluster's centre; the live cloud level supplies the base
		// darkness at draw, so a sliding level deepens the same clouds instead of reseeding them.
		struct cloud_puff
		{
			float offset_x = 0.0f;
			float offset_y = 0.0f;
			float radius = 0.0f;
			float alpha_scale = 1.0f;
		};
		// One cloud of the PERSISTENT field, seeded once and drifting forever; it materializes past its own
		// cover threshold, so a sliding level grows and dissolves clouds in place (a relayout jumped the sky).
		struct cloud
		{
			float base_x = 0.0f; // pattern-space anchor (world px modulo the pattern period)
			float base_y = 0.0f;
			float drift_scale = 1.0f;
			float extent = 0.0f;    // the widest reach of any puff from the center (collision + flash size)
			float threshold = 0.0f; // the cloud level at which this cluster starts to materialize
			std::vector<cloud_puff> puffs;
		};
		// A candidate shaft: a fixed spot on the drifting deck, lit only while the clouds measure a hole over it.
		struct light_shaft
		{
			float base_x = 0.0f; // pattern-space anchor, exactly like a cluster's
			float base_y = 0.0f;
			float width = 0.0f; // how wide the hole is, world px
			float phase = 0.0f; // its own place in the breathing cycle, so shafts never pulse in unison
		};
		// HB-0905: one snowflake (snowfall.js spawn): like a drop it lands on a fixed WORLD point, its path solved back
		// from there, so it always lands exactly where it chose.
		struct flake
		{
			float impact_x = 0.0f; // the WORLD point this flake lands on
			float impact_y = 0.0f;
			float height = 0.0f;     // remaining fall, ground px
			float fall_speed = 0.0f; // ground px/s, before the hang wave
			float hang_hz = 0.0f;
			int size_tier = 0; // the largest size it may show (index into flake_sizes), by its landing row
			float alpha = 0.0f;
			int design = 0;
			float spin = 0.0f; // radians
			float tumble_hz = 0.0f;
			float sway_hz = 0.0f;
			float flutter_hz = 0.0f;
			float spiral_hz = 0.0f; // 0: no spiral; signed for the turn
			float phase = 0.0f;
		};
		// The faint mark a flake leaves where it lands, fading out.
		struct settle_mark
		{
			float x = 0.0f; // world px
			float y = 0.0f;
			float alpha = 0.0f;
			double age_seconds = 0.0;
		};
		// A colliding pair's midpoint a strike may land on.
		struct strike_candidate
		{
			double x = 0.0;
			double y = 0.0;
			double extent = 0.0;
		};
		// The strike's life at this instant: its reach (fraction of full) and brightness (1 = peak), through
		// BLOOM, DIM and SHRINK - the user-specified lifecycle.
		struct flash_state
		{
			bool active = false;
			double radius_scale = 0.0;
			double brightness = 0.0;
		};

		// The anchor tuning rows, indexed by weather_type and cloud_density.
		static constexpr std::array<weather_tuning, weather_type_count> weather_tunings{{
			{0, 0.0f, 0.0f, 0.0f, 0, 0.0},        // none
			{70, 340.0f, 6.0f, 8.0f, 1, 0.05},    // drizzle
			{170, 480.0f, 10.0f, 12.0f, 2, 0.10}, // rainy
			{300, 620.0f, 14.0f, 16.0f, 3, 0.17}, // heavy_rain
			{380, 700.0f, 16.0f, 20.0f, 4, 0.24}, // thunderstorm
		}};
		static constexpr std::array<cloud_tuning, cloud_density_count> cloud_tunings{{
			{0, 0.0f},   // clear
			{12, 46.0f}, // light
			{26, 60.0f}, // cloudy
			{46, 74.0f}, // dense
		}};

		static constexpr double half = 0.5;
		static constexpr float half_f = 0.5f;
		static constexpr float channel_max_f = 255.0f;
		static constexpr std::uint64_t weather_seed = 0x7261696eull; // fixed ("rain") -> reproducible captures

		// The wind: drops and clouds travel down-LEFT, so the rain enters from the top and the right.
		static constexpr float wind_shear = 0.35f;              // sideways px per px of fall
		static constexpr float drop_speed_jitter = 0.25f;       // per-drop +/- fraction of the base speed
		static constexpr float rain_spawn_margin = 0.15f;       // impact points spawn this far past the view's edges
		static constexpr double rain_right_bias_exponent = 0.8; // < 1 skews spawn x toward the windward edge
		static constexpr double drop_height_min_fraction = 0.5; // a respawned drop's fall, in view heights
		static constexpr double drop_height_max_fraction = 1.3;
		static constexpr double initial_fill_min_fraction = 0.05; // an initial fill staggers its arrivals

		// The splashes.
		static constexpr color rain_streak_color = world_colors::rain_streak;
		static constexpr color ripple_color = world_colors::rain_ripple;
		static constexpr color speck_color = world_colors::rain_speck;
		static constexpr int ripple_texture_size = 64;
		static constexpr double ripple_lifetime_seconds = 0.45;
		static constexpr float ripple_squash = 0.45f; // ground ellipse: height = width * squash (the oblique view)
		static constexpr double ripple_size_min = 0.7; // no two ripples alike
		static constexpr double ripple_size_max = 1.15;
		static constexpr double ripple_start_scale = 0.25; // a ripple grows from this share as it fades
		static constexpr double ripple_peak_alpha = 150.0;
		static constexpr double speck_lifetime_seconds = 0.28;
		static constexpr float speck_gravity = 640.0f; // px/s^2 pulling the splash specks back down
		static constexpr float speck_launch_speed = 90.0f;
		static constexpr double speck_forward_share = 0.5; // specks kick back into the wind less than with it
		static constexpr double speck_min_up_share = 0.4;
		static constexpr int speck_size_pixels = 1;
		static constexpr double speck_peak_alpha = 200.0;
		// A streak is a dotted slant: one dot every step px of its length.
		static constexpr int streak_step_pixels = 2;
		static constexpr int streak_dot_width = 1;
		static constexpr int streak_dot_height = 2;

		// HB-0905: the snowfall, ported from the approved snow painter (src/tools/snow_painter/snowfall.js; "snowfall is
		// approved", 2026-12-08). Every number below is the painter's. The one change: the wind's ground axes are
		// mirrored left-right so the snow drifts down-LEFT with the rain (the world has one wind, PM 2026-12-08).
		static constexpr double flake_height_scale = 0.74; // cos 42.3 deg: screen px per ground px of height
		static constexpr double flake_axis_degrees = 34.0; // the wind's ground axis, on screen
		static constexpr std::array<float, 2> flake_fall_speed{38.0f, 62.0f}; // ground px/s (a tile is 32)
		static constexpr double flake_hang_depth = 0.65;                        // the speed wave: 0.35 .. 1.65 x the pace
		static constexpr std::array<float, 2> flake_hang_hz{0.12f, 0.3f};
		static constexpr std::array<double, 2> flake_spawn_height_share{0.5, 1.25}; // start height, view heights
		static constexpr double flake_wind_base = 14.0; // ground px/s along the wind axis
		static constexpr double flake_wind_gust = 12.0;
		static constexpr double flake_gust_period_seconds = 7.0;
		static constexpr double flake_sway_amplitude = 9.0; // ground px along the other axis
		static constexpr std::array<float, 2> flake_sway_hz{0.15f, 0.35f};
		static constexpr double flake_flutter_amplitude = 1.2;
		static constexpr std::array<float, 2> flake_flutter_hz{1.5f, 3.0f};
		static constexpr double flake_flutter_phase_scale = 3.0;
		static constexpr double flake_spiral_share = 0.35; // some flakes circle as they come down
		static constexpr double flake_spiral_radius = 5.0;
		static constexpr std::array<float, 2> flake_spiral_hz{0.25f, 0.5f};
		static constexpr double flake_calm_height = 70.0; // below this the float calms to nothing at touchdown
		static constexpr double settle_mark_seconds = 0.8;
		static constexpr double settle_mark_alpha = 0.5;
		// a flake shows at most 12 / 6 / 3 px above these heights, 1 px below the last
		static constexpr float flake_step_large = 90.0f;
		static constexpr float flake_step_medium = 45.0f;
		static constexpr float flake_step_small = 18.0f;
		static constexpr double flake_level_squash = 0.673; // a level crystal is drawn at this height ratio
		static constexpr std::array<float, 2> flake_tumble_hz{0.2f, 0.6f};
		static constexpr int flake_squash_from_size = 6; // smaller flakes never tumble-squash
		// landing row share of the view -> largest size tier, alpha: glassy, the world shows through (user, 2026-12-08)
		static constexpr std::array<double, 2> flake_tier_row_shares{0.34, 0.68};
		static constexpr std::array<int, 3> flake_tier_sizes{1, 2, 3}; // indices into flake_sizes: 3, 6, 12 px
		static constexpr std::array<float, 3> flake_tier_alphas{0.35f, 0.45f, 0.55f};
		static constexpr double flake_glint_alpha = 0.95;
		static constexpr double flake_facets = 6.0; // six-fold: a facet faces the light every 60 deg
		static constexpr double flake_glint_power = 10.0;
		static constexpr double flake_glint_floor = 0.02;  // a dimmer flash is not drawn
		static constexpr double flake_moon_glint = 0.45;   // glints under the moon against the sun's 1 (app.js MOON_GLINT)
		static constexpr double flake_density_per_mpx = 900.0; // flakes per million view px at precipitation 1, intensity 1
		static constexpr double flake_min_density_share = 0.25; // intensity 0 keeps a quarter ("minimal but visible")
		static constexpr double pixels_per_mpx = 1e6;
		static constexpr int flake_cull_margin = 12; // a flake this far off the view still draws (the largest art)
		// The atlas (general.hba, baked from src/tools/snowflake_art): per design, the body at 1/3/6/12 px, then its
		// glint layer at the same sizes. The frame order is the contract; load checks every frame's size.
		static constexpr std::string_view flake_art_path = "sprites/snowflakes/00";
		static constexpr std::array<int, 4> flake_sizes{1, 3, 6, 12};
		static constexpr int flake_layers = 2;
		static constexpr int flake_frames_per_design = flake_layers * static_cast<int>(flake_sizes.size());

		// Clouds: clusters of overlapping puffs with a READABLE EDGE (one big blob only re-tinted the scene -
		// user feedback), in a wrapping world pattern drifting with the wind.
		static constexpr float cloud_pattern_period = 4096.0f; // world px; the cloud field tiles at this period
		static constexpr int cloud_puffs_min = 6;
		static constexpr int cloud_puffs_max = 11;
		static constexpr float cloud_puff_radius_min = 90.0f;
		static constexpr float cloud_puff_radius_max = 210.0f;
		static constexpr float cloud_spread_x = 340.0f; // how far puffs scatter from the cluster center
		static constexpr float cloud_spread_y = 170.0f; // flatter than wide, like real cumulus
		static constexpr float cloud_squash = 0.62f;    // puff ellipse: shallower than the ground ripples
		static constexpr float cloud_drift_speed = 14.0f; // px/s along the wind
		static constexpr double cloud_drift_scale_min = 0.7;
		static constexpr double cloud_drift_scale_max = 1.3;
		static constexpr double puff_alpha_scale_min = 0.75;
		static constexpr int cloud_puff_texture_size = 256;
		// The widest a cluster can reach past its centre - pattern instances beyond it cannot touch the view.
		static constexpr float cluster_max_extent = cloud_spread_x + cloud_puff_radius_max;
		// A cluster fades in and grows over this band of the level past its threshold, born this big.
		static constexpr float cloud_fade_band = 0.06f;
		static constexpr float cloud_min_scale = 0.55f;
		// The shade tints carry a LITTLE colour for depth (user spec, subtle); the occluder carries none.
		static constexpr color cloud_shadow_day = world_colors::cloud_shadow_day;
		static constexpr color cloud_shadow_night = world_colors::cloud_shadow_night;
		static constexpr color occluder_tint = world_colors::cloud_occluder;
		// ~44 tiles up, in world px so this file needs no game constants.
		static constexpr double cloud_deck_altitude_pixels = 1408.0;

		// Light shafts: generous candidates, since most are shut at any moment.
		static constexpr int shaft_count = 26;
		static constexpr int shaft_texture_size = 128;
		static constexpr float shaft_width_min = 70.0f;  // how wide the hole is, world px
		static constexpr float shaft_width_max = 165.0f;
		static constexpr float shaft_screen_length = 520.0f; // longer than the view, so it enters from off the top
		static constexpr float shaft_ground_flare = 1.45f;   // how much wider it is where it lands
		static constexpr float shaft_peak_alpha = 46.0f;     // an atmosphere, not a spotlight
		static constexpr float shaft_min_openness = 0.12f;   // below this the hole is not worth a draw call
		static constexpr float shaft_min_run = 1.0f;         // a shorter run has no direction to fall along
		static constexpr float shaft_min_alpha = 1.0f;       // below one 8-bit step
		static constexpr double shaft_cover_floor = 0.10;    // no cloud, no holes, no shafts
		static constexpr double shaft_cover_full = 0.42;     // by here the sky has enough structure for full rays
		static constexpr double shaft_breath_speed = 0.55;
		static constexpr double shaft_breath_depth = 0.18;
		// ADDITIVE tints, so the colour lives in the channel RATIO: the night blue is deliberately saturated.
		static constexpr color shaft_day = world_colors::shaft_day;
		static constexpr color shaft_night = world_colors::shaft_night;
		static constexpr double moon_shaft_strength = 0.70; // against a noon sun; see moon_shaft_share

		// Lightning belongs to the thunderstorm band, born where two clouds COLLIDE and spanning double the
		// producing cloud (user spec); its whole life stays near half a second (user: never past 1 s).
		static constexpr double lightning_active_level = 0.85;
		static constexpr double lightning_first_delay_seconds = 4.0;
		static constexpr double lightning_min_gap_seconds = 6.0;
		static constexpr double lightning_max_gap_seconds = 16.0;
		static constexpr double lightning_bloom_seconds = 0.08;   // radius 0 -> full (eased out, fast)
		static constexpr double lightning_dim_min_seconds = 0.25; // brightness peak -> residual (rolled per strike)
		static constexpr double lightning_dim_max_seconds = 0.40;
		static constexpr double lightning_shrink_seconds = 0.18;      // the dim patch pulls in and is gone
		static constexpr double lightning_residual_brightness = 0.18; // the lingering glow before the shrink
		static constexpr double lightning_flash_cloud_scale = 2.0;    // flash radius = this x the producing cloud
		static constexpr double lightning_collision_fraction = 0.75;  // how deeply clouds must overlap to "collide"
		static constexpr float collision_presence_floor = 0.5f;       // only half-materialized clouds collide
		static constexpr double flash_idle = -1.0;                    // m_flash_age_seconds with no flash running
		// The strike lands in a RING around the view centre (the player), never on them, and away from the last
		// bolt (user 2026-09-08). Fractions of the view's half-diagonal, so they track the zoom.
		static constexpr double lightning_near_exclusion_fraction = 0.35;     // 140 px at zoom 1
		static constexpr double lightning_far_reach_fraction = 1.25;          // 500 px: far enough out to still be seen
		static constexpr double lightning_restrike_exclusion_fraction = 0.30; // 120 px at zoom 1
		// Bounded re-rolls of the no-collision scatter before the last roll is taken anyway.
		static constexpr int lightning_scatter_attempts = 4;
		static constexpr double lightning_scatter_full_turn = two_pi; // the scatter's bearing range
		// The strike's peak on the 0..1 lighting scale - the envelope the thunder watches.
		static constexpr double lightning_peak_strength = 0.85;
		// The channel reaches the deck, so mostly its last stretch is on screen.
		static constexpr double strike_channel_height = 900.0; // world px above the ground it lands on
		static constexpr double strike_lean_max = 260.0;       // how far off vertical the top can sit
		static constexpr int strike_subdivisions = 5;          // 2 points -> 33
		static constexpr double strike_jitter_pixels = 86.0;   // the first break's sideways throw
		static constexpr double strike_jitter_falloff = 0.55;  // and how much smaller each pass gets

		// The tuning curves.
		[[nodiscard]] static double lerp(double from, double to, double amount);
		// One channel, and a colour, blended along the day curve (shared by the cloud shades and the shafts).
		[[nodiscard]] static std::uint8_t blend_day_night(std::uint8_t day_channel, std::uint8_t night_channel,
		                                                  double day_strength);
		[[nodiscard]] static color blend_day_night(const color& day, const color& night, double day_strength);
		[[nodiscard]] static weather_tuning weather_tuning_at(double level01);
		[[nodiscard]] static cloud_tuning cloud_tuning_at(double level01);
		// The cover level holding `count` clouds - the inverse cluster-count curve (cluster i's threshold).
		[[nodiscard]] static double level_for_cloud_count(double count);

		// Pattern space.
		// The shortest separation on the pattern torus, folded into [-half_period, +half_period].
		[[nodiscard]] static double wrap_delta(double delta);
		// A drifted coordinate wrapped into [0, period).
		[[nodiscard]] static double wrap_pattern(double raw);

		// The rain.
		void reseed_drop(drop& d, bool initial);
		void splash(float world_x, float world_y);

		// The snow (weather_snowfall.cpp).
		[[nodiscard]] flake spawn_flake(bool initial);
		void update_snowfall(double step_seconds, const ground_probe& walkable);
		// the flake's view-space centre this frame (its landing point, the wind still to ride, the float terms)
		void flake_view_point(const flake& f, double& view_x, double& view_y) const;
		void draw_flake(renderer& target, const flake& f) const;
		void draw_settle_marks(renderer& target) const;

		// The clouds.
		void seed_cloud_field(); // once, at construction: the dense sky's full set of clusters
		// How much cloud sits over a deck point, 0..1 - the shafts' hole test. Re-derives the drawn puff term for
		// term; keep it beside draw_cloud_shadows when changing either.
		[[nodiscard]] float cloud_coverage_at(double pattern_x, double pattern_y, double drift) const;
		// How present a cloud is at the current level (0..1), scaling its size and shadow together.
		[[nodiscard]] float cloud_presence(const cloud& cluster) const;

		// The lightning.
		// Pins a strike on a random qualifying cloud collision in the ring (or a ring scatter without one).
		void begin_strike();
		// Rolls this strike's channel, once, from the spot begin_strike just pinned.
		void build_strike_path();
		[[nodiscard]] flash_state flash_now() const;

		// The sky levels and their cached tuning (recomputed only when the level changes).
		double m_clouds01 = 0.0;
		double m_weather01 = 0.0;
		weather_tuning m_tuning{};

		// The view.
		int m_view_width = 0;
		int m_view_height = 0;
		double m_view_left = 0.0; // the view's world-space top-left, refreshed every frame
		double m_view_top = 0.0;
		double m_day_strength = 1.0;  // 1 = full day (warm cloud shadows), 0 = night (blue ones)
		double m_drift_seconds = 0.0; // accumulated cloud drift time

		// The rain and the clouds.
		std::vector<drop> m_drops;
		std::vector<ripple> m_ripples;
		std::vector<speck> m_specks;
		std::vector<cloud> m_cloud_blobs;
		std::vector<light_shaft> m_shafts;

		// The snow (HB-0905).
		bool m_snowing = false;
		double m_snow_intensity = 1.0;
		double m_snow_theta_degrees = 0.0;
		bool m_snow_sun = true;
		double m_snow_clock = 0.0;    // the gusts' and floats' clock
		bool m_flakes_started = false; // only the first fill spreads its arrivals (snowfall.js `started`)
		std::vector<flake> m_flakes;
		std::vector<settle_mark> m_settles;
		std::unique_ptr<texture> m_flake_sheet; // nullptr until the atlas loads
		std::vector<hb::shared::sprite_sheet::sprite_frame> m_flake_frames;
		int m_flake_designs = 0;
		bool m_flake_art_tried = false;

		// The lightning.
		double m_lightning_countdown_seconds = 0.0; // time until the next strike (thunderstorm only)
		double m_flash_age_seconds = flash_idle;    // seconds into the current flash; < 0 = no flash
		double m_flash_fade_seconds = 0.0;          // this strike's fade-out length (rolled per strike)
		float m_flash_x = 0.0f;                     // the strike's WORLD spot and ground reach
		float m_flash_y = 0.0f;
		float m_flash_radius = 0.0f;
		// Where the last bolt landed, so the next can refuse it; its own pair because the choice is made
		// before m_flash_x/y is overwritten, and the flag keeps the first strike from avoiding (0, 0).
		double m_last_strike_x = 0.0;
		double m_last_strike_y = 0.0;
		bool m_has_last_strike = false;
		std::vector<world_point> m_strike_path; // this strike's channel, rebuilt per strike

		// The lazily built textures.
		std::unique_ptr<texture> m_ripple_ring; // see make_ring
		std::unique_ptr<texture> m_cloud_puff;  // a soft blob, not a plateau (see make_cloud_puff)
		std::unique_ptr<texture> m_shaft_glow;

		hb::shared::util::rng m_rng;
	};

} // namespace hb::client
