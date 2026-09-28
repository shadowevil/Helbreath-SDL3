#include "weather.h"

#include "ui_effects.h" // make_ring / make_cloud_puff / make_shaft, and the shared glow_falloff profile

#include "shared/util/claude_testing.h" // DEF_CLAUDE_TESTING - the strike-placement debug line only
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace hb::client
{
	namespace
	{

		// The anchor tuning rows (weather_tuning lives in weather.h so it can be a cached member). Indexed by
		// weather_type; weather_tuning_at interpolates between them for the continuous in-between skies.
		constexpr std::array<weather_tuning, weather_type_count> weather_tunings{{
			{0, 0.0f, 0.0f, 0.0f, 0, 0.0},        // none
			{70, 340.0f, 6.0f, 8.0f, 1, 0.05},    // drizzle
			{170, 480.0f, 10.0f, 12.0f, 2, 0.10}, // rainy
			{300, 620.0f, 14.0f, 16.0f, 3, 0.17}, // heavy_rain
			{380, 700.0f, 16.0f, 20.0f, 4, 0.24}, // thunderstorm
		}};

		// Cloud cover per density anchor: how many clusters roam each pattern tile, and how dark a puff's
		// shadow is.
		//
		// THERE IS NO FLAT DIMMING TERM ANY MORE, and its absence is the point. Each anchor used to carry a
		// `gloom` that darkened the whole sky by a fixed amount for the cover - which was the only way clouds
		// could dim anything back when the puffs were PAINTED OVER the frame rather than taken out of the sky.
		// Now that they occlude, that dimming is delivered where the clouds actually are, and keeping the flat
		// term as well charged for the same cover twice: an overcast paid once in the mask and again in the
		// ambient (user). Storm gloom is a different thing and survives - see ambient_gloom.
		struct cloud_tuning
		{
			int cluster_count; // per pattern tile (cloud_pattern_period squared of world)
			float shadow_alpha;
		};
		constexpr std::array<cloud_tuning, cloud_density_count> cloud_tunings{{
			{0, 0.0f},   // clear
			{12, 46.0f}, // light
			{26, 60.0f}, // cloudy
			{46, 74.0f}, // dense
		}};

		// The tier rows are ANCHORS on the continuous 0..1 levels; every in-between value interpolates its
		// whole tuning row, so a sliding server level is a real in-between sky, never a snap between tiers.
		[[nodiscard]] double lerp(double from, double to, double amount)
		{
			return from + (to - from) * amount;
		}

		// One channel blended along the day curve. Both the cloud shadows and the light shafts pick a warm
		// daytime colour and a cool night one and cross-fade on the same strength, and both had their own
		// identical copy of this.
		[[nodiscard]] std::uint8_t blend_day_night(std::uint8_t day_channel, std::uint8_t night_channel,
		                                           double day_strength)
		{
			return static_cast<std::uint8_t>(
				std::lround(night_channel + (day_channel - night_channel) * day_strength));
		}

		[[nodiscard]] color blend_day_night(const color& day, const color& night, double day_strength)
		{
			return color{blend_day_night(day.r, night.r, day_strength),
			             blend_day_night(day.g, night.g, day_strength),
			             blend_day_night(day.b, night.b, day_strength), 0};
		}

		[[nodiscard]] weather_tuning weather_tuning_at(double level01)
		{
			const double level = std::clamp(level01, 0.0, 1.0);
			std::size_t upper = 1;
			while (upper < weather_type_count - 1 && level > weather_anchor_levels[upper])
			{
				++upper;
			}
			const std::size_t lower = upper - 1;
			const double span = weather_anchor_levels[upper] - weather_anchor_levels[lower];
			const double amount = span > 0.0 ? (level - weather_anchor_levels[lower]) / span : 0.0;
			const weather_tuning& a = weather_tunings[lower];
			const weather_tuning& b = weather_tunings[upper];
			weather_tuning blended;
			blended.drop_count = static_cast<int>(std::lround(lerp(a.drop_count, b.drop_count, amount)));
			blended.fall_speed = static_cast<float>(lerp(a.fall_speed, b.fall_speed, amount));
			blended.streak_length = static_cast<float>(lerp(a.streak_length, b.streak_length, amount));
			blended.ripple_radius = static_cast<float>(lerp(a.ripple_radius, b.ripple_radius, amount));
			blended.speck_count = static_cast<int>(std::lround(lerp(a.speck_count, b.speck_count, amount)));
			blended.gloom = lerp(a.gloom, b.gloom, amount);
			return blended;
		}

		[[nodiscard]] cloud_tuning cloud_tuning_at(double level01)
		{
			const double level = std::clamp(level01, 0.0, 1.0);
			std::size_t upper = 1;
			while (upper < cloud_density_count - 1 && level > cloud_anchor_levels[upper])
			{
				++upper;
			}
			const std::size_t lower = upper - 1;
			const double span = cloud_anchor_levels[upper] - cloud_anchor_levels[lower];
			const double amount = span > 0.0 ? (level - cloud_anchor_levels[lower]) / span : 0.0;
			const cloud_tuning& a = cloud_tunings[lower];
			const cloud_tuning& b = cloud_tunings[upper];
			cloud_tuning blended;
			blended.cluster_count =
				static_cast<int>(std::lround(lerp(a.cluster_count, b.cluster_count, amount)));
			blended.shadow_alpha = static_cast<float>(lerp(a.shadow_alpha, b.shadow_alpha, amount));
			return blended;
		}

		// lightning belongs to the thunderstorm band's reach of the precipitation level
		constexpr double lightning_active_level = 0.85;

		// The persistent cloud field: each cluster materializes once the cover level passes its threshold,
		// fading in and growing over this band of the level - and dissolving in place on the way down.
		constexpr float cloud_fade_band = 0.06f;
		constexpr float cloud_min_scale = 0.55f; // a cloud is born this big and grows to full presence

		// The cover level at which the field holds `count` clouds - the inverse of the cluster_count curve
		// across the anchors; cluster i gets level_for_cloud_count(i + 1) as its threshold.
		[[nodiscard]] double level_for_cloud_count(double count)
		{
			for (std::size_t upper = 1; upper < cloud_density_count; ++upper)
			{
				const double count_low = cloud_tunings[upper - 1].cluster_count;
				const double count_high = cloud_tunings[upper].cluster_count;
				if (count <= count_high || upper == cloud_density_count - 1)
				{
					const double span = count_high - count_low;
					const double amount = span > 0.0 ? (count - count_low) / span : 1.0;
					return lerp(cloud_anchor_levels[upper - 1], cloud_anchor_levels[upper],
					            std::clamp(amount, 0.0, 1.0));
				}
			}
			return 1.0;
		}

		// The wind: drops (and clouds) travel down-LEFT - the rain enters from the top and the right.
		constexpr float wind_shear = 0.35f;        // sideways px per px of fall
		constexpr float drop_speed_jitter = 0.25f; // per-drop +/- fraction of the base speed
		constexpr float rain_spawn_margin = 0.15f; // impact points spawn this far past the view's edges
		constexpr double rain_right_bias_exponent = 0.8; // < 1 skews spawn x toward the right (windward) edge
		constexpr double drop_height_min_fraction = 0.5; // a respawned drop's fall, in view heights
		constexpr double drop_height_max_fraction = 1.3;

		constexpr color rain_streak_color{188, 205, 224, 132}; // pale blue-gray, translucent
		constexpr color ripple_color{205, 220, 236, 0};        // alpha set per ripple as it fades
		constexpr color speck_color{212, 226, 240, 0};
		constexpr int ripple_texture_size = 64;
		constexpr double ripple_lifetime_seconds = 0.45;
		constexpr float ripple_squash = 0.45f; // ground ellipse: height = width * squash (the oblique view)
		constexpr double speck_lifetime_seconds = 0.28;
		constexpr float speck_gravity = 640.0f; // px/s^2 pulling the splash specks back down
		constexpr float speck_launch_speed = 90.0f;
		constexpr int speck_size_pixels = 1;

		// Clouds: clusters of overlapping plateau puffs make a lumpy silhouette with a READABLE EDGE (one
		// big radial blob only re-tinted the whole scene - user feedback). The clusters live in a wrapping
		// world-space pattern so coverage exists wherever the camera goes, drifting with the wind.
		constexpr float cloud_pattern_period = 4096.0f; // world px; the cloud field tiles at this period
		constexpr int cloud_puffs_min = 6;
		constexpr int cloud_puffs_max = 11;
		constexpr float cloud_puff_radius_min = 90.0f;
		constexpr float cloud_puff_radius_max = 210.0f;
		constexpr float cloud_spread_x = 340.0f; // how far puffs scatter from the cluster center
		constexpr float cloud_spread_y = 170.0f; // flatter than wide, like real cumulus
		constexpr float cloud_squash = 0.62f;    // puff ellipse: shallower than the ground ripples
		constexpr float cloud_drift_speed = 14.0f; // px/s along the wind
		// The shadow's tint carries a LITTLE color so the coverage has depth instead of flat darkness (user
		// spec, kept subtle): daylight shadows lean warm dark-yellow (sun filtering through the cloud),
		// night shadows lean blue (the moonlit sky) - blended on the same day curve as everything else.
		constexpr color cloud_shadow_day{64, 58, 32, 0};
		constexpr color cloud_shadow_night{34, 42, 66, 0};

		// THE SHORTEST SEPARATION ON THE PATTERN TORUS. The cloud field wraps every cloud_pattern_period, so a
		// raw difference is not a distance: a cluster sitting just past one edge of the period is a close
		// neighbour of a point just inside the other, and subtracting says it is a whole period away. Folding
		// into [-half_period, +half_period] is what makes "how far is this cluster from that sample" mean the
		// same thing everywhere in the pattern.
		//
		// It is ONE function now. Both consumers of pattern space - the collision scan that places a strike and
		// the coverage sampler that gates a shaft - carried their own private lambda copy of these four lines,
		// which is one copy too many for a rule keyed off a tuning constant: change the period and a missed copy
		// does not fail to build, it just quietly disagrees about who is next to whom.
		//
		// It cannot sit up beside lerp with the other small helpers, tempting as that is - it folds by
		// cloud_pattern_period, which is declared with the cloud constants just above and not before them.
		[[nodiscard]] double wrap_delta(double delta)
		{
			constexpr double half_period = cloud_pattern_period / 2.0;
			delta = std::fmod(delta + half_period, static_cast<double>(cloud_pattern_period));
			if (delta < 0.0)
			{
				delta += cloud_pattern_period;
			}
			return delta - half_period;
		}

		// Light shafts: candidate holes in the deck, gated by what the clouds actually do over them. The count
		// is generous because most are shut at any moment - only the ones that measure open get drawn.
		constexpr int shaft_count = 26;
		constexpr int shaft_texture_size = 128;
		constexpr float shaft_width_min = 70.0f;  // how wide the hole is, world px
		constexpr float shaft_width_max = 165.0f;
		constexpr float shaft_screen_length = 520.0f; // drawn reach; longer than the view, so it comes in from
		                                              // off the top rather than starting in mid-air
		constexpr float shaft_ground_flare = 1.45f;   // how much wider it is where it lands
		constexpr float shaft_peak_alpha = 46.0f;     // an atmosphere, not a spotlight
		constexpr float shaft_min_openness = 0.12f;   // below this the hole is not worth a draw call
		constexpr double shaft_cover_floor = 0.10;    // no cloud, no holes, no shafts
		constexpr double shaft_cover_full = 0.42;     // by here the sky has enough structure for full rays
		constexpr double shaft_breath_speed = 0.55;
		constexpr double shaft_breath_depth = 0.18;
		// Warm gold under the sun, cold blue under the moon. THESE ARE ADDITIVE TINTS, which is why the night
		// one is so much more saturated than a blue you would pick as paint: adding a channel can only ever
		// brighten, so a tint whose red sits near its blue lifts everything at once and reads as a white wash.
		// The colour has to come out of the RATIO between channels, not from the shade the numbers look like.
		constexpr color shaft_day{255, 226, 158, 0};
		constexpr color shaft_night{58, 108, 235, 0};
		constexpr double moon_shaft_strength = 0.70; // against a noon sun; see weather_system::moon_shaft_share

		// Lightning (thunderstorm only): born where two clouds COLLIDE - the strike pins to the nearest
		// colliding pair's midpoint and spans DOUBLE the producing cloud's size (user spec: the whole-view
		// wash left no findable edge). Its LIFE runs three phases (user spec): the radius BLOOMS out quickly
		// at full brightness, the envelope then DIMS to a low residual while the shape holds, and finally it
		// SHRINKS away quickly to nothing. The life still runs in full and the thunder still rides it; the
		// light the strike used to throw is gone (.claude/design/plans/partial/lighting-rework.md 1a).
		constexpr double lightning_first_delay_seconds = 4.0;
		constexpr double lightning_min_gap_seconds = 6.0;
		constexpr double lightning_max_gap_seconds = 16.0;
		// the whole strike stays near the half-second mark (user spec: never past 1s)
		constexpr double lightning_bloom_seconds = 0.08;   // radius 0 -> full (eased out, fast)
		constexpr double lightning_dim_min_seconds = 0.25; // brightness peak -> residual (rolled per strike)
		constexpr double lightning_dim_max_seconds = 0.40;
		constexpr double lightning_shrink_seconds = 0.18;      // the dim patch pulls in and is gone
		constexpr double lightning_residual_brightness = 0.18; // the lingering glow before the shrink
		constexpr double lightning_flash_cloud_scale = 2.0;   // flash radius = this x the producing cloud
		// The channel the strike comes down. It reaches from the cloud deck to the ground, so most of it is
		// off the top of the view and what you see is the last stretch arriving - which is what a strike looks
		// like from underneath it.
		constexpr double strike_channel_height = 900.0; // world px above the ground it lands on
		constexpr double strike_lean_max = 260.0;       // how far off vertical the top can sit
		constexpr int strike_subdivisions = 5;          // 2 points -> 33
		constexpr double strike_jitter_pixels = 86.0;   // the first break's sideways throw
		constexpr double strike_jitter_falloff = 0.55;  // and how much smaller each pass gets
		constexpr double lightning_collision_fraction = 0.75; // how deeply clouds must overlap to "collide"
		// WHERE A STRIKE IS ALLOWED TO LAND, as a RING around the view centre rather than a point.
		//
		// The view centre IS the player - the camera anchors them at 320,248 of the 640x480 view - and two
		// separate faults both delivered bolts straight onto their tile (user, 2026-09-08: "the lightning
		// strikes from weather has striked the same spot (my tile) like 4-5 times"). A sky with no colliding
		// pair fell back to the view centre EXACTLY; a sky with pairs took the one whose midpoint was NEAREST
		// the view centre, which barely changes from strike to strike because clouds drift at 14 px/s and
		// strikes come 6-16 s apart. The ring answers the first, the random draw in begin_strike answers the
		// second, and neither touches WHERE lightning comes from - it is still born where two clouds collide
		// (.claude/design/decisions/shadows/sky-and-weather.md), only which collision is chosen has changed.
		//
		// All of these are FRACTIONS OF THE VIEW rather than pixel counts. The world view is 640x480 scaled by
		// the camera zoom, so a raw number would quietly mean something different at 2x; the reference is the
		// view's HALF-DIAGONAL (400 px at zoom 1), which is the one length that is already a radius.
		constexpr double lightning_near_exclusion_fraction = 0.35; // 140 px at zoom 1: never on the viewer
		constexpr double lightning_far_reach_fraction = 1.25;      // 500 px: far enough out to still be seen
		// And how far apart two CONSECUTIVE strikes must be. A random draw can still land twice in the same
		// place by chance, and one unlucky pair of rolls is indistinguishable from the old deterministic bug to
		// whoever is watching the sky - so the last strike's spot is remembered and excluded.
		constexpr double lightning_restrike_exclusion_fraction = 0.30; // 120 px at zoom 1
		// How many times the no-collision fallback re-rolls its scatter to clear that exclusion before taking
		// the last roll anyway. Bounded on purpose: the ring is wide enough that the first roll clears it
		// nearly always, and a loop that cannot end has no business on a per-strike path.
		constexpr int lightning_scatter_attempts = 4;
		constexpr double lightning_scatter_full_turn = 2.0 * std::numbers::pi; // the scatter's bearing range
		// How bright the strike reads at its centre at peak, on the 0..1 scale the rest of the lighting uses.
		// It lit the scene and cast shadows through this; now it is only the envelope the ambient director
		// tests for a rising edge, and it is kept in those units so the strike still describes itself the way
		// the emitter that returns will need it to (.claude/design/plans/partial/lighting-rework.md 1a).
		constexpr double lightning_peak_strength = 0.85;
		constexpr int cloud_puff_texture_size = 256;

		constexpr std::uint64_t weather_seed = 0x7261696eull; // fixed ("rain") -> reproducible captures

	} // namespace

	weather_system::weather_system() : m_rng(weather_seed)
	{
		seed_cloud_field(); // the dense sky's full set, once - the level only materializes/dissolves
	}

	void weather_system::set_levels(double clouds01, double weather01)
	{
		clouds01 = std::clamp(clouds01, 0.0, 1.0);
		weather01 = std::clamp(weather01, 0.0, 1.0);
		constexpr double level_epsilon = 0.001; // below the wire's own resolution
		if (std::abs(clouds01 - m_clouds01) < level_epsilon
		    && std::abs(weather01 - m_weather01) < level_epsilon)
		{
			return;
		}
		const bool storm_starts =
			weather01 >= lightning_active_level && m_weather01 < lightning_active_level;
		m_clouds01 = clouds01;
		m_weather01 = weather01;
		// cache the interpolated tuning for this level once; update/splash/streak-draw read the member
		// instead of re-searching + re-lerping the anchor rows every frame (same value, computed here).
		m_tuning = weather_tuning_at(m_weather01);
		// the drop pool tracks the interpolated tuning; growth joins mid-air, shrink just truncates
		// (the survivors keep falling), so a sliding level never visibly resets the rain
		const std::size_t old_count = m_drops.size();
		m_drops.resize(static_cast<std::size_t>(m_tuning.drop_count));
		for (std::size_t i = old_count; i < m_drops.size(); ++i)
		{
			reseed_drop(m_drops[i], true);
		}
		// the clouds never reseed: the persistent field materializes/dissolves per-cluster around the
		// sliding level (cloud_presence), so cover changes grow and shrink in place
		if (storm_starts)
		{
			// a fresh storm schedules its first strike at the fixed capture-friendly delay
			m_lightning_countdown_seconds = lightning_first_delay_seconds;
		}
	}

	void weather_system::set_view(int view_width, int view_height)
	{
		if (view_width == m_view_width && view_height == m_view_height)
		{
			return;
		}
		m_view_width = view_width;
		m_view_height = view_height;
		for (drop& d : m_drops)
		{
			reseed_drop(d, true);
		}
	}

	void weather_system::set_view_origin(double world_left, double world_top)
	{
		m_view_left = world_left;
		m_view_top = world_top;
	}

	void weather_system::set_day_strength(double day_strength)
	{
		m_day_strength = std::clamp(day_strength, 0.0, 1.0);
	}

	void weather_system::reseed_drop(drop& d, bool initial)
	{
		// the impact point lands within the CURRENT view (world space), a little past every edge, with
		// spawn x skewed toward the windward (right) side; the fall height staggers the arrivals
		const double u = std::pow(m_rng.range_real(0.0, 1.0), rain_right_bias_exponent);
		const double span = 1.0 + 2.0 * rain_spawn_margin;
		d.impact_x =
			static_cast<float>(m_view_left + m_view_width * (u * span - rain_spawn_margin));
		d.impact_y = static_cast<float>(
			m_view_top + m_view_height * m_rng.range_real(-rain_spawn_margin, 1.0 + rain_spawn_margin));
		d.height = static_cast<float>(
			m_view_height * m_rng.range_real(drop_height_min_fraction, drop_height_max_fraction));
		if (initial)
		{
			// an initial fill spreads the arrivals so a fresh storm does not land as one wave
			d.height = static_cast<float>(d.height * m_rng.range_real(0.05, 1.0));
		}
		d.speed_scale =
			static_cast<float>(m_rng.range_real(1.0 - drop_speed_jitter, 1.0 + drop_speed_jitter));
	}

	void weather_system::seed_cloud_field()
	{
		// the FULL dense-sky population, positioned once for the whole session; cluster i materializes
		// as the cover level passes its threshold, so the count curve emerges without any relayout
		const int field_size = cloud_tunings[cloud_density_count - 1].cluster_count;
		m_cloud_blobs.clear();
		m_cloud_blobs.resize(static_cast<std::size_t>(field_size));
		int index = 0;
		for (cloud& cluster : m_cloud_blobs)
		{
			cluster.base_x = static_cast<float>(m_rng.range_real(0.0, cloud_pattern_period));
			cluster.base_y = static_cast<float>(m_rng.range_real(0.0, cloud_pattern_period));
			cluster.drift_scale = static_cast<float>(m_rng.range_real(0.7, 1.3));
			cluster.threshold = static_cast<float>(level_for_cloud_count(index + 1.0));
			++index;
			const int puff_count = m_rng.range(cloud_puffs_min, cloud_puffs_max);
			cluster.puffs.resize(static_cast<std::size_t>(puff_count));
			cluster.extent = 0.0f;
			for (cloud_puff& puff : cluster.puffs)
			{
				puff.offset_x = static_cast<float>(m_rng.range_real(-cloud_spread_x, cloud_spread_x));
				puff.offset_y = static_cast<float>(m_rng.range_real(-cloud_spread_y, cloud_spread_y));
				puff.radius =
					static_cast<float>(m_rng.range_real(cloud_puff_radius_min, cloud_puff_radius_max));
				puff.alpha_scale = static_cast<float>(m_rng.range_real(0.75, 1.0));
				// the cluster's true reach: the farthest any puff's rim gets from the center (sizes
				// the collision test and this cloud's lightning)
				cluster.extent = std::max(
					cluster.extent, std::hypot(puff.offset_x, puff.offset_y) + puff.radius);
			}
		}
		// the shaft candidates share the pattern space but not the cluster positions - they are laid down
		// independently and then measured against whatever cloud happens to sit over them
		m_shafts.resize(static_cast<std::size_t>(shaft_count));
		for (light_shaft& shaft : m_shafts)
		{
			shaft.base_x = static_cast<float>(m_rng.range_real(0.0, cloud_pattern_period));
			shaft.base_y = static_cast<float>(m_rng.range_real(0.0, cloud_pattern_period));
			shaft.width = static_cast<float>(m_rng.range_real(shaft_width_min, shaft_width_max));
			shaft.phase = static_cast<float>(m_rng.range_real(0.0, std::numbers::pi * 2.0));
		}
	}

	float weather_system::cloud_presence(const cloud& cluster) const
	{
		// smoothstepped fade across the band above the cloud's threshold: it grows in and dissolves
		// out IN PLACE as the level slides, instead of popping with a relayout
		const float raw = (static_cast<float>(m_clouds01) - cluster.threshold) / cloud_fade_band;
		const float clamped = std::clamp(raw, 0.0f, 1.0f);
		return clamped * clamped * (3.0f - 2.0f * clamped);
	}

	void weather_system::splash(float world_x, float world_y)
	{
		ripple born;
		born.x = world_x;
		born.y = world_y;
		born.max_radius =
			m_tuning.ripple_radius * static_cast<float>(m_rng.range_real(0.7, 1.15)); // no two alike
		m_ripples.push_back(born);
		for (int i = 0; i < m_tuning.speck_count; ++i)
		{
			speck s;
			s.x = world_x;
			s.y = world_y;
			// specks kick up and out; the wind keeps them drifting the same way as the rain
			s.velocity_x = static_cast<float>(m_rng.range_real(-speck_launch_speed, speck_launch_speed * 0.5));
			s.velocity_y = -static_cast<float>(m_rng.range_real(speck_launch_speed * 0.4, speck_launch_speed));
			m_specks.push_back(s);
		}
	}

	void weather_system::update(double step_seconds, const ground_probe& walkable)
	{
		if (m_view_width <= 0 || m_view_height <= 0)
		{
			return;
		}
		m_drift_seconds += step_seconds;
		// each drop closes on its own WORLD impact point (the map owns it; the camera just watches),
		// splashes on walkable ground, and respawns over wherever the view is now
		for (drop& d : m_drops)
		{
			d.height -= m_tuning.fall_speed * d.speed_scale * static_cast<float>(step_seconds);
			if (d.height <= 0.0f)
			{
				if (walkable && walkable(d.impact_x, d.impact_y))
				{
					splash(d.impact_x, d.impact_y);
				}
				reseed_drop(d, false);
			}
		}
		// ripples age out; specks fly their little arc
		std::erase_if(m_ripples, [&](ripple& r)
		{
			r.age_seconds += step_seconds;
			return r.age_seconds >= ripple_lifetime_seconds;
		});
		std::erase_if(m_specks, [&](speck& s)
		{
			s.age_seconds += step_seconds;
			s.velocity_y += speck_gravity * static_cast<float>(step_seconds);
			s.x += s.velocity_x * static_cast<float>(step_seconds);
			s.y += s.velocity_y * static_cast<float>(step_seconds);
			return s.age_seconds >= speck_lifetime_seconds;
		});
		// lightning: only a thunderstorm strikes; a running flash ages through bloom -> dim -> shrink
		if (m_flash_age_seconds >= 0.0)
		{
			m_flash_age_seconds += step_seconds;
			if (m_flash_age_seconds
			    >= lightning_bloom_seconds + m_flash_fade_seconds + lightning_shrink_seconds)
			{
				m_flash_age_seconds = -1.0;
			}
		}
		if (m_weather01 >= lightning_active_level)
		{
			m_lightning_countdown_seconds -= step_seconds;
			if (m_lightning_countdown_seconds <= 0.0)
			{
				begin_strike();
				m_lightning_countdown_seconds =
					m_rng.range_real(lightning_min_gap_seconds, lightning_max_gap_seconds);
			}
		}
	}

	void weather_system::begin_strike()
	{
		m_flash_age_seconds = 0.0;
		m_flash_fade_seconds = m_rng.range_real(lightning_dim_min_seconds, lightning_dim_max_seconds);
		// LIGHTNING IS STILL BORN WHERE CLOUDS COLLIDE: scan the drifting pairs for overlapping clusters,
		// take each colliding pair's midpoint as a CANDIDATE, and strike at one of them, sized off the
		// bigger of the two clouds. What changed is which candidate (see the ring constants above): the
		// strike used to be the minimum over that set - the pair nearest the view centre - which is the
		// same pair for several strikes running because clouds drift far slower than strikes arrive, and
		// the empty set fell through to the view centre itself, which is the player. Now the set is
		// filtered to a ring the viewer is not standing in, one member is DRAWN AT RANDOM, and an empty
		// set scatters on that same ring instead of pinning to the middle of it.
		const double view_center_x = m_view_left + m_view_width * 0.5;
		const double view_center_y = m_view_top + m_view_height * 0.5;
		// The ring, in world px, off the view's half-diagonal so it tracks the camera zoom.
		const double view_reach =
			std::hypot(static_cast<double>(m_view_width), static_cast<double>(m_view_height)) * 0.5;
		const double near_limit = view_reach * lightning_near_exclusion_fraction;
		const double far_limit = view_reach * lightning_far_reach_fraction;
		const double restrike_exclusion = view_reach * lightning_restrike_exclusion_fraction;
		// Far enough from the last bolt to read as a different one. Vacuously true for the first strike of
		// a storm, which has nothing to be too close to.
		const auto clears_last_strike = [this, restrike_exclusion](double x, double y)
		{
			return !m_has_last_strike
			       || std::hypot(x - m_last_strike_x, y - m_last_strike_y) >= restrike_exclusion;
		};
		constexpr double fallback_extent = cloud_spread_x + cloud_puff_radius_max;
		const double drift = m_drift_seconds * cloud_drift_speed;
		// separations below are wrap-aware: the file-local wrap_delta, shared with the coverage sampler
		// (it used to be a private lambda here and a second identical one there)
		// only clouds that are substantially materialized can collide (half presence or better)
		constexpr float collision_presence_floor = 0.5f;
		// A plain local, on the same reasoning build_strike_path's `broken` gives: this runs once per
		// strike, every 6-16 seconds, so a member reused across calls saves an allocation nobody is making
		// often enough to notice.
		struct strike_candidate
		{
			double x;
			double y;
			double extent;
		};
		std::vector<strike_candidate> candidates;
		for (std::size_t i = 0; i < m_cloud_blobs.size(); ++i)
		{
			const cloud& first = m_cloud_blobs[i];
			const float first_presence = cloud_presence(first);
			if (first_presence < collision_presence_floor)
			{
				continue;
			}
			const double first_x = first.base_x - drift * first.drift_scale;
			const double first_y = first.base_y + drift * first.drift_scale * wind_shear;
			for (std::size_t j = i + 1; j < m_cloud_blobs.size(); ++j)
			{
				const cloud& second = m_cloud_blobs[j];
				if (cloud_presence(second) < collision_presence_floor)
				{
					continue;
				}
				const double second_x = second.base_x - drift * second.drift_scale;
				const double second_y = second.base_y + drift * second.drift_scale * wind_shear;
				const double delta_x = wrap_delta(second_x - first_x);
				const double delta_y = wrap_delta(second_y - first_y);
				const double reach = (first.extent + second.extent) * lightning_collision_fraction;
				if (std::hypot(delta_x, delta_y) > reach)
				{
					continue; // drifting past each other, not colliding
				}
				// The collision midpoint, placed at its pattern instance nearest the view centre. This part
				// is NOT the bias - the cloud field tiles every 4096 px, so every collision has infinitely
				// many instances and only the nearest one could ever be on screen. The bias was taking the
				// minimum over the pairs afterwards, which is what the ring and the draw below replace.
				const double mid_raw_x = first_x + delta_x * 0.5;
				const double mid_raw_y = first_y + delta_y * 0.5;
				const double mid_x =
					mid_raw_x + cloud_pattern_period * std::round((view_center_x - mid_raw_x) / cloud_pattern_period);
				const double mid_y =
					mid_raw_y + cloud_pattern_period * std::round((view_center_y - mid_raw_y) / cloud_pattern_period);
				const double distance = std::hypot(mid_x - view_center_x, mid_y - view_center_y);
				if (distance < near_limit || distance > far_limit || !clears_last_strike(mid_x, mid_y))
				{
					continue; // on the viewer, off past the horizon, or where the last bolt already went
				}
				candidates.push_back(strike_candidate{mid_x, mid_y, std::max(first.extent, second.extent)});
			}
		}
		double strike_x = 0.0;
		double strike_y = 0.0;
		double strike_extent = fallback_extent;
		if (!candidates.empty())
		{
			const auto drawn =
				static_cast<std::size_t>(m_rng.range(0, static_cast<int>(candidates.size()) - 1));
			strike_x = candidates[drawn].x;
			strike_y = candidates[drawn].y;
			strike_extent = candidates[drawn].extent;
		}
		else
		{
			// NO QUALIFYING COLLISION, and this is the branch that used to strike the player. A thin or
			// fading storm has no pair at half presence or better, so it took this path every time and put
			// every bolt on the same tile. Scatter on the ring instead: a bearing and a radius, re-rolled a
			// bounded number of times if it lands on top of the last one.
			for (int attempt = 0; attempt < lightning_scatter_attempts; ++attempt)
			{
				const double bearing = m_rng.range_real(0.0, lightning_scatter_full_turn);
				const double radius = m_rng.range_real(near_limit, far_limit);
				strike_x = view_center_x + std::cos(bearing) * radius;
				strike_y = view_center_y + std::sin(bearing) * radius;
				if (clears_last_strike(strike_x, strike_y))
				{
					break;
				}
			}
		}
		m_flash_x = static_cast<float>(strike_x);
		m_flash_y = static_cast<float>(strike_y);
		m_flash_radius = static_cast<float>(strike_extent * lightning_flash_cloud_scale);
		m_last_strike_x = strike_x;
		m_last_strike_y = strike_y;
		m_has_last_strike = true;
#ifdef DEF_CLAUDE_TESTING
		// The one thing that makes this fault checkable rather than a matter of watching the sky: a dozen
		// strikes should print a dozen different spots, none of them the view centre.
		hb::log::debug("lightning strike at ({:.0f}, {:.0f}) - {} candidate(s), view centre ({:.0f}, "
		               "{:.0f}), offset {:.0f} px",
		               strike_x, strike_y, candidates.size(), view_center_x, view_center_y,
		               std::hypot(strike_x - view_center_x, strike_y - view_center_y));
#endif
		build_strike_path();
	}

	void weather_system::build_strike_path()
	{
		// MIDPOINT DISPLACEMENT: start with the straight line from the cloud to the ground, then repeatedly
		// break every segment at its middle and push that break sideways. The jitter halves each pass, so the
		// first passes decide the bolt's big lean and the last ones only roughen it - which is what gives a
		// channel its shape at every scale instead of an evenly wiggly line.
		//
		// The lean is rolled once and applied at the TOP, so a bolt comes down at an angle rather than
		// straight into the floor - a perfectly vertical strike reads as a dropped rod.
		const double lean = m_rng.range_real(-strike_lean_max, strike_lean_max);
		m_strike_path.clear();
		m_strike_path.push_back(world_point{m_flash_x + lean, m_flash_y - strike_channel_height});
		m_strike_path.push_back(world_point{m_flash_x, m_flash_y});
		// a plain local: this runs once per strike, every 6-16 seconds, so a member reused across calls
		// would be saving an allocation nobody is making often enough to notice
		std::vector<world_point> broken;
		for (int pass = 0; pass < strike_subdivisions; ++pass)
		{
			const double jitter = strike_jitter_pixels * std::pow(strike_jitter_falloff, pass);
			broken.clear();
			for (std::size_t i = 0; i + 1 < m_strike_path.size(); ++i)
			{
				const world_point a = m_strike_path[i];
				const world_point b = m_strike_path[i + 1];
				broken.push_back(a);
				const double dx = b.x - a.x;
				const double dy = b.y - a.y;
				const double length = std::hypot(dx, dy);
				if (length <= 0.0)
				{
					continue;
				}
				// pushed along the segment's own perpendicular, so the kink is across the bolt's direction of
				// travel wherever that happens to point
				const double offset = m_rng.range_real(-jitter, jitter);
				broken.push_back(world_point{(a.x + b.x) * 0.5 - dy / length * offset,
				                             (a.y + b.y) * 0.5 + dx / length * offset});
			}
			broken.push_back(m_strike_path.back());
			m_strike_path.swap(broken);
		}
	}

	// A LAYER, NOT A BACKDROP. Roughly a mile up in the fiction, and what matters mechanically is that it is
	// FINITE: an infinitely distant deck would drop its shadow straight down and throw parallel shafts, where
	// a layer at a real height offsets its shadow with the sun and spreads its shafts as they descend.
	// Tuned as a multiple of the tile size so it scales with the world rather than with a screen.
	double weather_system::cloud_altitude_pixels()
	{
		// ~44 tiles up. Stated in world px rather than tiles so this file keeps its very short include list -
		// it pulls in no game constants today and one altitude is not worth changing that.
		return 1408.0;
	}

	double weather_system::moon_shaft_share()
	{
		return moon_shaft_strength;
	}

	void weather_system::draw_cloud_shadows(renderer& target, cloud_mode mode, float ground_offset_x,
	                                        float ground_offset_y)
	{
		if (m_cloud_blobs.empty())
		{
			return;
		}
		if (m_cloud_puff == nullptr)
		{
			m_cloud_puff = make_cloud_puff(target, cloud_puff_texture_size);
		}
		const rect glow_source{0, 0, cloud_puff_texture_size, cloud_puff_texture_size};
		// AS AN OCCLUDER THE COLOUR GOES, and that is the point rather than a loss. These puffs land in a
		// shadow mask that MULTIPLIES, so a neutral grey removes a fraction of the sky's light and lets what
		// remains keep its own colour - which is already the moon and skyglow the fill provides. The tinted
		// version had to invent a colour for shade because it was painting over the frame instead of taking
		// light out of it, and that is exactly the "occludes AND colours" conflation the plan flagged.
		//
		// WHAT THE A/B ACTUALLY COMPARES, spelled out because the honest answer changed when the flat ambient
		// term was deleted. It compares the MECHANISM, not the old frame. Both branches lay down the same puffs
		// in the same
		// places at the same alpha; the only difference is the operator - a mask multiply here, a coloured
		// alpha-over there - which is exactly the "occludes, or occludes AND colours" question worth judging
		// side by side, and arguably a cleaner experiment than the one it replaced.
		//
		// It is NOT the pre-occlusion frame any more. That frame also carried a flat ambient dimming per
		// cover tier (cloud_tuning::gloom, 0.03 / 0.08 / 0.14 across light / cloudy / dense), and deleting
		// that was right for the occluder - it billed one overcast twice - but it left for BOTH branches, so
		// the tint path is now the old tint MINUS the old ambient.
		//
		// The flat term cannot be restored from inside this function, which is why this says so rather than
		// doing it. It reaches the frame through ambient_gloom(), which the caller reads ONCE at the top of
		// the frame to scale the celestial fills - before it knows which branch this call will take - and
		// there is no bounded "dim the whole light buffer" primitive available here to stand in for it:
		// add_light_fill only ever ADDS, and a view-sized fill_rect would miss the buffer's smooth-scroll
		// margin, which renderer.h warns about in as many words. Putting it back means gating the caller's
		// own sky_keep on the same setting, on that side of the API.
		//
		// the shadow tint when it is a tint at all: warm dark-yellow by day, cool blue by night, riding the
		// same day curve as the rest of the lighting
		const color shadow_tint = mode == cloud_mode::occlude
		                              ? color{0, 0, 0, 0}
		                              : blend_day_night(cloud_shadow_day, cloud_shadow_night, m_day_strength);
		const float shadow_alpha = cloud_tuning_at(m_clouds01).shadow_alpha;
		// the widest a cluster can reach past its center - pattern instances beyond it cannot touch us
		constexpr float cluster_extent = cloud_spread_x + cloud_puff_radius_max;
		const double drift = m_drift_seconds * cloud_drift_speed;
		for (const cloud& cluster : m_cloud_blobs)
		{
			const float presence = cloud_presence(cluster);
			if (presence <= 0.0f)
			{
				continue; // above the current cover level - not materialized
			}
			// the cluster's drifted position, wrapped into pattern space (the wind blows down-left,
			// matching the rain's shear direction)
			const double raw_x = cluster.base_x - drift * cluster.drift_scale;
			const double raw_y = cluster.base_y + drift * cluster.drift_scale * wind_shear;
			const double wrapped_x = raw_x - cloud_pattern_period * std::floor(raw_x / cloud_pattern_period);
			const double wrapped_y = raw_y - cloud_pattern_period * std::floor(raw_y / cloud_pattern_period);
			// Place every pattern instance whose art could touch the view.
			//
			// THE VIEW IS TESTED IN CLOUD SPACE, which means backing the ground offset out of it: a puff is
			// DRAWN at its cloud position plus the deck's displacement, so the clouds that can show are the
			// ones whose position lands in (view - offset), not in the view itself. Culling against the raw
			// view made clouds vanish as you walked away from them and pop back when you returned - the shadow
			// was on screen while the cloud that cast it had been judged out of range (user report).
			const double cull_left = m_view_left - static_cast<double>(ground_offset_x);
			const double cull_top = m_view_top - static_cast<double>(ground_offset_y);
			// CEIL on the lower bound, FLOOR on the upper: the first instance wanted is the smallest k at or
			// AFTER the left edge, and floor returns the largest k at or before it - one whole column further
			// out than anything that can be seen, plus the matching row, every frame.
			const double first_kx = std::ceil((cull_left - cluster_extent - wrapped_x) / cloud_pattern_period);
			const double last_kx =
				std::floor((cull_left + m_view_width + cluster_extent - wrapped_x) / cloud_pattern_period);
			const double first_ky = std::ceil((cull_top - cluster_extent - wrapped_y) / cloud_pattern_period);
			const double last_ky =
				std::floor((cull_top + m_view_height + cluster_extent - wrapped_y) / cloud_pattern_period);
			for (double ky = first_ky; ky <= last_ky; ky += 1.0)
			{
				for (double kx = first_kx; kx <= last_kx; kx += 1.0)
				{
					// THE SHADOW LANDS WHERE THE SUN PUTS IT, not directly underneath. The offset is the
					// cloud layer's own displacement, worked out by the caller from the sun's real position
					// and the deck's altitude - so cloud shadows slide across the map through the day and
					// stretch out at dawn and dusk instead of sitting pinned beneath their cloud at noon
					// forever.
					const float center_x =
						static_cast<float>(wrapped_x + kx * cloud_pattern_period - m_view_left) + ground_offset_x;
					const float center_y =
						static_cast<float>(wrapped_y + ky * cloud_pattern_period - m_view_top) + ground_offset_y;
					// a materializing cloud grows from cloud_min_scale to full size while its shadow
					// deepens with the same presence - and shrinks/fades the same way on the way out
					const float grown = cloud_min_scale + (1.0f - cloud_min_scale) * presence;
					for (const cloud_puff& puff : cluster.puffs)
					{
						// overlapping plateau puffs union into one lumpy shape; where they stack the
						// shadow deepens a little, reading as the cloud's own density. The darkness
						// follows the LIVE cloud level, so a sliding cover deepens in place.
						const float radius = puff.radius * grown;
						target.draw_tinted_scaled(
							*m_cloud_puff, glow_source, center_x + puff.offset_x * grown - radius,
							center_y + puff.offset_y * grown - radius * cloud_squash, radius * 2.0f,
							radius * cloud_squash * 2.0f,
							color{shadow_tint.r, shadow_tint.g, shadow_tint.b,
						          static_cast<std::uint8_t>(std::clamp(
									  shadow_alpha * puff.alpha_scale * presence, 0.0f, 255.0f))});
					}
				}
			}
		}
	}

	// THIS MUST MEASURE THE PUFF THAT IS ACTUALLY DRAWN, and twice now it has not. Read
	// draw_cloud_shadows beside it before touching either: every term below is there to match a term of
	// that draw, and the two going out of step is not a visible bug in the clouds - it is a bug in the
	// SHAFTS, which ask this function whether they have a hole to shine through and get told about a sky
	// that is not on screen.
	//
	// A PREVIOUS PASS FIXED ONLY THE FALLOFF CURVE. It replaced a re-typed profile with a call to
	// glow_falloff and left a comment claiming the sampler now used "the SAME profile the puff is drawn
	// with" - true of the curve, false of the two things that decide where the curve is evaluated at all:
	//
	//   SHAPE. The draw is an ELLIPSE - draw_tinted_scaled is handed half-extents (radius,
	//   radius * cloud_squash), so a puff's shadow reaches only 0.62 of its width in y. This tested a
	//   CIRCLE: cloud_squash appeared nowhere in it. Take a 200 px puff and sample below its centre. At
	//   150 px the drawn shadow has been over since 124 px and the truth is 0, while the circle still
	//   reported 0.149; even at 100 px, genuinely inside the shadow, the circle read 0.453 against a true
	//   0.099. Open sky and thin fringe alike came back as cloud, at every one of the shaft candidates.
	//
	//   ACCUMULATION. The draw ALPHA-COMPOSITES its overlapping puffs; this SUMMED them and clamped at the
	//   end. A cluster is 6 to 11 puffs scattered +/-170 px in y, so three or four routinely cover one
	//   sample: with the over-read above feeding it, the sum passed 1.0 well outside the cluster's real
	//   mass and clamped flat to 1.0 across its whole bounding disc. openness = (1 - coverage)^2 is then
	//   exactly 0, which is below shaft_min_openness, so the shaft was culled. It was culled precisely when
	//   the feature is supposed to work, too - shafts also need cover >= shaft_cover_floor before they
	//   switch on at all, so a sky with enough cloud to open the gate had, under this arithmetic, no gaps
	//   left to shine through. The rays were near-invisible at cloudy and dense.
	//
	// The compositing recurrence below is what alpha-over converges to: laying alpha a over an accumulated
	// opacity c leaves c + a * (1 - c), i.e. 1 - the product of the transmittances, which is the same
	// number the renderer ends up with pixel by pixel.
	//
	// ONE TERM OF THE DRAW IS DELIBERATELY ABSENT: shadow_alpha. The draw multiplies by it because that is
	// how DARK a cloud's shadow is painted; this function answers how much CLOUD is overhead, which is
	// geometry and stays 0..1 whatever the shade is tuned to. Folding it in would cut every reading to
	// under a third of itself - the table runs 46 to 74 out of 255 - and report a dense overcast as open
	// sky. How cloudy it is enters the shafts separately, as the cover ramp in draw_light_shafts.
	float weather_system::cloud_coverage_at(double pattern_x, double pattern_y, double drift) const
	{
		float coverage = 0.0f;
		for (const cloud& cluster : m_cloud_blobs)
		{
			const float presence = cloud_presence(cluster);
			if (presence <= 0.0f)
			{
				continue;
			}
			const double raw_x = cluster.base_x - drift * cluster.drift_scale;
			const double raw_y = cluster.base_y + drift * cluster.drift_scale * wind_shear;
			const double grown = cloud_min_scale + (1.0 - cloud_min_scale) * presence;
			const double to_x = wrap_delta(raw_x - pattern_x);
			const double to_y = wrap_delta(raw_y - pattern_y);
			// A CONSERVATIVE box, and it stays square on purpose. cluster.extent is the farthest any puff's
			// rim reaches at full size, so it over-covers in y twice over - the puffs are squashed by
			// cloud_squash and grown is at most 1 - but a reject here must never drop a puff that would have
			// contributed, and squeezing the y bound to buy a handful of skipped ellipse tests is not worth
			// the chance of getting that inequality subtly wrong.
			if (std::abs(to_x) > cluster.extent || std::abs(to_y) > cluster.extent)
			{
				continue; // this cluster cannot reach the sample, whatever its puffs are doing
			}
			for (const cloud_puff& puff : cluster.puffs)
			{
				// the draw's destination rect, term for term: centre at the puff's grown offset from the
				// cluster, half-width radius, half-height radius * cloud_squash
				const double radius_x = puff.radius * grown;
				const double radius_y = radius_x * cloud_squash;
				const double delta_x = to_x + puff.offset_x * grown;
				const double delta_y = to_y + puff.offset_y * grown;
				// the texture's own falloff coordinate: 0 at the centre, 1 at the rim OF THAT ELLIPSE, which
				// is what the scaled blit stretches its radial profile across
				const double normalized = std::hypot(delta_x / radius_x, delta_y / radius_y);
				if (normalized >= 1.0)
				{
					continue; // outside the shape that gets drawn, so it contributes nothing
				}
				// the same profile by calling the same function with the same constants (see make_cloud_puff),
				// scaled by the same two per-puff terms the draw's alpha carries
				const auto contribution =
					static_cast<float>(glow_falloff(normalized, cloud_puff_core, cloud_puff_tail_power))
					* puff.alpha_scale * presence;
				// COMPOSITE, DO NOT SUM - the puffs overlap and the renderer blends them, so what stacks is
				// the transmittance, not the opacity
				coverage += contribution * (1.0f - coverage);
			}
		}
		// each contribution is already 0..1 and the recurrence cannot leave that range, so this clamp is
		// only insurance against float drift - it is no longer load-bearing the way it was when a sum of
		// four overlapping puffs relied on it to stay a probability
		return std::clamp(coverage, 0.0f, 1.0f);
	}

	void weather_system::draw_light_shafts(renderer& target, float ground_offset_x, float ground_offset_y,
	                                       float strength)
	{
		if (m_shafts.empty() || strength <= 0.0f)
		{
			return;
		}
		// NO CLOUDS MEANS NO SHAFTS, and this is the gate that makes that true. Coverage alone cannot
		// decide it: an empty sky measures as open EVERYWHERE, which would fill a clear noon with beams.
		// A shaft needs something to be a hole IN, so it ramps in with the cover.
		const auto activity = static_cast<float>(std::clamp(
			(m_clouds01 - shaft_cover_floor) / (shaft_cover_full - shaft_cover_floor), 0.0, 1.0));
		if (activity <= 0.0f)
		{
			return;
		}
		if (m_shaft_glow == nullptr)
		{
			m_shaft_glow = make_shaft(target, shaft_texture_size);
		}
		const rect shaft_source{0, 0, shaft_texture_size, shaft_texture_size};
		// warm gold by day, pale blue by night - the same day curve the rest of the lighting rides
		const color shaft_tint = blend_day_night(shaft_day, shaft_night, m_day_strength);
		// THE DIRECTION A SHAFT RUNS is the line from the cloud down to the ground it lights, and both
		// ends are already known: the ground point is the cloud's position plus the deck offset (exactly
		// where its shadow would land), and the cloud is that offset back and one altitude UP. So the
		// screen vector is the offset plus the height, and it comes out near-vertical at noon and strongly
		// raked at dawn without any of it being angled by hand.
		const auto altitude = static_cast<float>(cloud_altitude_pixels());
		const float run_x = ground_offset_x;
		const float run_y = ground_offset_y + altitude;
		const float run_length = std::hypot(run_x, run_y);
		if (run_length <= 1.0f)
		{
			return;
		}
		const float dir_x = run_x / run_length;
		const float dir_y = run_y / run_length;
		const float normal_x = -dir_y;
		const float normal_y = dir_x;
		const double drift = m_drift_seconds * cloud_drift_speed;
		for (const light_shaft& shaft : m_shafts)
		{
			// a shaft rides the deck at the base drift rate; the clusters that gate it drift at their own
			// scales, so holes open and close over it and the beams sweep rather than blink in place
			const double raw_x = shaft.base_x - drift;
			const double raw_y = shaft.base_y + drift * wind_shear;
			const double wrapped_x = raw_x - cloud_pattern_period * std::floor(raw_x / cloud_pattern_period);
			const double wrapped_y = raw_y - cloud_pattern_period * std::floor(raw_y / cloud_pattern_period);
			// cull in cloud space, the same correction the shadows needed: the quad is DRAWN offset, so
			// what matters is whether its position lands in (view - offset), generously margined because a
			// shaft reaches a long way up and to the side of the point it lands on
			const double cull_left = m_view_left - static_cast<double>(ground_offset_x);
			const double cull_top = m_view_top - static_cast<double>(ground_offset_y);
			const double margin = shaft_screen_length + shaft.width * shaft_ground_flare;
			// ceil/floor, for the reason spelled out in draw_cloud_shadows
			const double first_kx = std::ceil((cull_left - margin - wrapped_x) / cloud_pattern_period);
			const double last_kx =
				std::floor((cull_left + m_view_width + margin - wrapped_x) / cloud_pattern_period);
			const double first_ky = std::ceil((cull_top - margin - wrapped_y) / cloud_pattern_period);
			const double last_ky =
				std::floor((cull_top + m_view_height + margin - wrapped_y) / cloud_pattern_period);
			for (double ky = first_ky; ky <= last_ky; ky += 1.0)
			{
				for (double kx = first_kx; kx <= last_kx; kx += 1.0)
				{
					const double sample_x = wrapped_x + kx * cloud_pattern_period;
					const double sample_y = wrapped_y + ky * cloud_pattern_period;
					const float coverage = cloud_coverage_at(sample_x, sample_y, drift);
					// squared, so a shaft goes out decisively as cloud closes over it instead of lingering
					// as a ghost under half a puff
					const float openness = (1.0f - coverage) * (1.0f - coverage);
					if (openness <= shaft_min_openness)
					{
						continue;
					}
					// a slow breath, its own for each shaft: air moves, and a beam that holds perfectly
					// steady reads as a painted triangle
					const auto breath = static_cast<float>(
						1.0 + shaft_breath_depth * std::sin(m_drift_seconds * shaft_breath_speed + shaft.phase));
					const float alpha = shaft_peak_alpha * openness * activity * strength * breath;
					if (alpha < 1.0f)
					{
						continue;
					}
					const auto ground_x =
						static_cast<float>(sample_x - m_view_left) + ground_offset_x;
					const auto ground_y = static_cast<float>(sample_y - m_view_top) + ground_offset_y;
					const float cloud_x = ground_x - dir_x * shaft_screen_length;
					const float cloud_y = ground_y - dir_y * shaft_screen_length;
					// A SHAFT WIDENS ON THE WAY DOWN. The sun's rays are parallel, so strictly it should
					// not - but the deck is a mile up and not at infinity, and the spread is what stops the
					// beam reading as a flat stripe laid over the picture.
					const float top_half = shaft.width * 0.5f;
					const float base_half = top_half * shaft_ground_flare;
					// texture is length along X, width along Y: TL/BL are the cloud end, TR/BR the ground
					const float corner_xs[4] = {cloud_x - normal_x * top_half, ground_x - normal_x * base_half,
					                            ground_x + normal_x * base_half, cloud_x + normal_x * top_half};
					const float corner_ys[4] = {cloud_y - normal_y * top_half, ground_y - normal_y * base_half,
					                            ground_y + normal_y * base_half, cloud_y + normal_y * top_half};
					target.draw_quad_additive(
						*m_shaft_glow, shaft_source, corner_xs, corner_ys,
						color{shaft_tint.r, shaft_tint.g, shaft_tint.b,
					          static_cast<std::uint8_t>(std::clamp(alpha, 0.0f, 255.0f))});
				}
			}
		}
	}

	void weather_system::draw_ground_splashes(renderer& target)
	{
		if (m_ripple_ring == nullptr)
		{
			m_ripple_ring = make_ring(target, ripple_texture_size);
		}
		const auto view_x = [&](float world_x) { return static_cast<float>(world_x - m_view_left); };
		const auto view_y = [&](float world_y) { return static_cast<float>(world_y - m_view_top); };
		// ripples first (they lie flat on the ground, under the splash specks)
		const rect ring_source{0, 0, ripple_texture_size, ripple_texture_size};
		for (const ripple& r : m_ripples)
		{
			const double life = r.age_seconds / ripple_lifetime_seconds;                // 0 -> 1
			const float radius = r.max_radius * static_cast<float>(0.25 + 0.75 * life); // grows as it fades
			const auto alpha = static_cast<std::uint8_t>(std::lround(150.0 * (1.0 - life)));
			target.draw_tinted_scaled(*m_ripple_ring, ring_source, view_x(r.x) - radius,
			                          view_y(r.y) - radius * ripple_squash, radius * 2.0f,
			                          radius * ripple_squash * 2.0f,
			                          color{ripple_color.r, ripple_color.g, ripple_color.b, alpha});
		}
		for (const speck& s : m_specks)
		{
			const double life = s.age_seconds / speck_lifetime_seconds;
			const auto alpha = static_cast<std::uint8_t>(std::lround(200.0 * (1.0 - life)));
			target.fill_rect(rect{static_cast<int>(std::lround(view_x(s.x))),
			                      static_cast<int>(std::lround(view_y(s.y))), speck_size_pixels,
			                      speck_size_pixels},
			                 color{speck_color.r, speck_color.g, speck_color.b, alpha});
		}
	}

	bool weather_system::falling_streak_impact(std::size_t index, float& world_x, float& world_y) const
	{
		if (index >= m_drops.size())
		{
			return false;
		}
		const drop& d = m_drops[index];
		world_x = d.impact_x;
		world_y = d.impact_y;
		return true;
	}

	void weather_system::draw_falling_streak(renderer& target, std::size_t index) const
	{
		if (index >= m_drops.size())
		{
			return;
		}
		// the streak draws up-wind of its impact point by its remaining fall - a short slanted line
		// sliding toward a FIXED world spot. Look is unchanged from the old draw_ground_weather loop;
		// only WHEN it draws changed (the caller now interleaves it with the world by its impact tile).
		const drop& d = m_drops[index];
		const float head_x = static_cast<float>(d.impact_x - m_view_left) + d.height * wind_shear;
		const float head_y = static_cast<float>(d.impact_y - m_view_top) - d.height;
		if (head_x < -m_tuning.streak_length
		    || head_x > static_cast<float>(m_view_width) + m_tuning.streak_length
		    || head_y < -m_tuning.streak_length
		    || head_y > static_cast<float>(m_view_height) + m_tuning.streak_length)
		{
			return; // off-view this frame (the same cull the ground-level loop applied)
		}
		const int steps = static_cast<int>(m_tuning.streak_length);
		for (int i = 0; i < steps; i += 2)
		{
			const float t = static_cast<float>(i);
			const auto alpha = static_cast<std::uint8_t>(
				rain_streak_color.a - i * rain_streak_color.a / (steps > 0 ? steps : 1));
			target.fill_rect(rect{static_cast<int>(std::lround(head_x + t * wind_shear)),
			                      static_cast<int>(std::lround(head_y - t)), 1, 2},
			                 color{rain_streak_color.r, rain_streak_color.g, rain_streak_color.b,
			                       alpha});
		}
	}

	weather_system::flash_state weather_system::flash_now() const
	{
		flash_state state;
		if (m_flash_age_seconds < 0.0)
		{
			return state;
		}
		state.active = true;
		const double age = m_flash_age_seconds;
		if (age < lightning_bloom_seconds)
		{
			// BLOOM: the radius races outward (eased so the front decelerates), light already at peak
			const double grow = age / lightning_bloom_seconds;
			state.radius_scale = grow * (2.0 - grow); // ease-out
			state.brightness = 1.0;
		}
		else if (age < lightning_bloom_seconds + m_flash_fade_seconds)
		{
			// DIM: the shape holds while the light dies down to the lingering residual
			const double fade = (age - lightning_bloom_seconds) / m_flash_fade_seconds;
			const double remaining = 1.0 - fade;
			state.radius_scale = 1.0;
			state.brightness =
				lightning_residual_brightness + (1.0 - lightning_residual_brightness) * remaining * remaining;
		}
		else
		{
			// SHRINK: the dim patch pulls in quickly and is gone
			const double shrink =
				(age - lightning_bloom_seconds - m_flash_fade_seconds) / lightning_shrink_seconds;
			const double remaining = std::clamp(1.0 - shrink, 0.0, 1.0);
			state.radius_scale = remaining * remaining; // ease-in: accelerates away
			state.brightness = lightning_residual_brightness;
		}
		return state;
	}

	double weather_system::ambient_gloom() const
	{
		// THE STORM ALONE, not the cover. What is left here is the haze a downpour puts BETWEEN you and
		// everything - rain in the air, which dims the whole view and has no shape on the ground. The cover's
		// own share was removed with cloud_tuning::gloom: the puffs occlude the sky directly now, so charging
		// for them here as well dimmed an overcast twice over (user).
		//
		// Reads the CACHED tuning, which is what m_tuning exists for - re-interpolating the anchor table here
		// is exactly the per-frame work set_levels does once so nothing downstream has to.
		//
		// THE CAP CANNOT BIND TODAY, and it is kept anyway - deliberately, so nobody reads it as an active
		// clamp and nobody deletes it as dead weight. It used to bind: cover gloom topped out at 0.14 and
		// storm gloom at 0.24, and a dense thunderstorm summed to 0.38. With cloud_tuning::gloom gone the
		// most this can return is the thunderstorm anchor's own 0.24 (interpolation between two anchors
		// never exceeds the larger), which is below 0.35 by a comfortable margin.
		//
		// What it guards is the TABLE, not the numbers currently in it. weather_tunings is tuning data that
		// gets retuned by hand, and a storm pushed past a third would black the scene out with no build
		// error and no obvious culprit; one comparison in a once-per-frame call is a cheap price for that
		// never happening. Treat it as the ceiling storm gloom is allowed to be retuned up to, not as a
		// calculation.
		constexpr double gloom_cap = 0.35; // capped well below blackout - the scene must stay playable
		return std::min(m_tuning.gloom, gloom_cap);
	}

	weather_system::flash_light weather_system::current_flash_light() const
	{
		flash_light light;
		const flash_state state = flash_now();
		if (!state.active || state.radius_scale <= 0.0)
		{
			return light;
		}
		light.world_x = m_flash_x;
		light.world_y = m_flash_y;
		light.radius_x = m_flash_radius * state.radius_scale;
		light.radius_y = light.radius_x * ripple_squash; // the ground ellipse the strike covers
		light.strength = lightning_peak_strength * state.brightness;
		return light;
	}

} // namespace hb::client
