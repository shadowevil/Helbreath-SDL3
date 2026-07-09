#include "weather.h"

#include "ui_effects.h" // make_ring (the ripple) + make_flat_glow (lightning wash, cloud puffs)

#include <algorithm>
#include <cmath>
#include <limits>

namespace hb::client
{
namespace
{

// One row of tuning per weather type: drop count/speed set the curtain's density, streak length its
// look, ripple size and speck count the impact violence, gloom the sky darkening. Drizzle is barely
// there; thunderstorm is a wall of water. (Indexed by weather_type.)
struct weather_tuning
{
	int drop_count;
	float fall_speed;    // px/s of remaining-fall consumed (the wind shear adds the sideways part)
	float streak_length; // px of visible streak per drop
	float ripple_radius; // full-grown ripple radius, px
	int speck_count;     // splash specks per impact
	double gloom;        // how much this weather alone dims the ambient
};
constexpr weather_tuning weather_tunings[weather_type_count] = {
	{0, 0.0f, 0.0f, 0.0f, 0, 0.0},        // none
	{70, 340.0f, 6.0f, 8.0f, 1, 0.05},    // drizzle
	{170, 480.0f, 10.0f, 12.0f, 2, 0.10}, // rainy
	{300, 620.0f, 14.0f, 16.0f, 3, 0.17}, // heavy_rain
	{380, 700.0f, 16.0f, 20.0f, 4, 0.24}, // thunderstorm
};

// Cloud cover per density anchor: how many clusters roam each pattern tile, how dark a puff's
// shadow is, and the flat ambient dimming that comes with the cover.
struct cloud_tuning
{
	int cluster_count; // per pattern tile (cloud_pattern_period squared of world)
	float shadow_alpha;
	double gloom;
};
constexpr cloud_tuning cloud_tunings[cloud_density_count] = {
	{0, 0.0f, 0.0},    // clear
	{12, 46.0f, 0.03}, // light
	{26, 60.0f, 0.08}, // cloudy
	{46, 74.0f, 0.14}, // dense
};

// The tier rows are ANCHORS on the continuous 0..1 levels; every in-between value interpolates its
// whole tuning row, so a sliding server level is a real in-between sky, never a snap between tiers.
[[nodiscard]] double lerp(double from, double to, double amount)
{
	return from + (to - from) * amount;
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
	blended.gloom = lerp(a.gloom, b.gloom, amount);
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

// Lightning (thunderstorm only): born where two clouds COLLIDE - the strike pins to the nearest
// colliding pair's midpoint and its wash spans DOUBLE the producing cloud's size (user spec: the
// whole-view wash left no findable edge). Its LIFE runs three phases (user spec): the radius BLOOMS
// out quickly at full brightness, the light then DIMS to a low residual while the shape holds -
// leaving a slightly-brighter patch - and finally the patch SHRINKS away quickly to nothing.
constexpr double lightning_first_delay_seconds = 4.0;
constexpr double lightning_min_gap_seconds = 6.0;
constexpr double lightning_max_gap_seconds = 16.0;
// the whole strike stays near the half-second mark (user spec: never past 1s)
constexpr double lightning_bloom_seconds = 0.08;   // radius 0 -> full (eased out, fast)
constexpr double lightning_dim_min_seconds = 0.25; // brightness peak -> residual (rolled per strike)
constexpr double lightning_dim_max_seconds = 0.40;
constexpr double lightning_shrink_seconds = 0.18;      // the dim patch pulls in and is gone
constexpr double lightning_residual_brightness = 0.18; // the lingering glow before the shrink
constexpr double lightning_light_alpha = 255.0;  // the light-layer wash at peak (true scene light)
constexpr double lightning_kicker_alpha = 150.0; // the post-composite white-out at peak
constexpr double lightning_flash_cloud_scale = 2.0;   // flash radius = this x the producing cloud
constexpr double lightning_collision_fraction = 0.75; // how deeply clouds must overlap to "collide"
// the strike's shadow strength at its center at peak brightness: brighter than any lamp or the
// midday sun's claim is not needed - just enough that at night the bolt owns every caster it lights
constexpr double lightning_shadow_opacity = 0.85;
constexpr int flat_glow_texture_size = 256;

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
	// the drop pool tracks the interpolated tuning; growth joins mid-air, shrink just truncates
	// (the survivors keep falling), so a sliding level never visibly resets the rain
	const weather_tuning tuning = weather_tuning_at(m_weather01);
	const std::size_t old_count = m_drops.size();
	m_drops.resize(static_cast<std::size_t>(tuning.drop_count));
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
	const weather_tuning tuning = weather_tuning_at(m_weather01);
	ripple born;
	born.x = world_x;
	born.y = world_y;
	born.max_radius =
		tuning.ripple_radius * static_cast<float>(m_rng.range_real(0.7, 1.15)); // no two alike
	m_ripples.push_back(born);
	for (int i = 0; i < tuning.speck_count; ++i)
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
	const weather_tuning tuning = weather_tuning_at(m_weather01);
	// each drop closes on its own WORLD impact point (the map owns it; the camera just watches),
	// splashes on walkable ground, and respawns over wherever the view is now
	for (drop& d : m_drops)
	{
		d.height -= tuning.fall_speed * d.speed_scale * static_cast<float>(step_seconds);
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
		// capture aid: with the strobe latched, a fresh strike begins the moment one ends
		if (m_lightning_strobe && m_flash_age_seconds < 0.0)
		{
			begin_strike();
		}
	}
}

void weather_system::begin_strike()
{
	m_flash_age_seconds = 0.0;
	m_flash_fade_seconds = m_rng.range_real(lightning_dim_min_seconds, lightning_dim_max_seconds);
	// lightning is born where clouds COLLIDE: scan the drifting pairs for overlapping clusters and
	// strike at the colliding pair's midpoint nearest the view center, sized off the bigger of the
	// two clouds. A sky with no colliding pair (or no clouds at all) falls back to the view center
	// with a typical doubled-cloud reach, so a storm never goes silent.
	const double view_center_x = m_view_left + m_view_width * 0.5;
	const double view_center_y = m_view_top + m_view_height * 0.5;
	constexpr double fallback_extent = cloud_spread_x + cloud_puff_radius_max;
	double best_x = view_center_x;
	double best_y = view_center_y;
	double best_extent = fallback_extent;
	double best_distance = std::numeric_limits<double>::max();
	const double drift = m_drift_seconds * cloud_drift_speed;
	constexpr double half_period = cloud_pattern_period / 2.0;
	// wrap-aware separation on the pattern torus: the shortest of the mirrored distances
	const auto wrap_delta = [&](double delta)
	{
		delta = std::fmod(delta + half_period, cloud_pattern_period);
		if (delta < 0.0)
		{
			delta += cloud_pattern_period;
		}
		return delta - half_period;
	};
	// only clouds that are substantially materialized can collide (half presence or better)
	constexpr float collision_presence_floor = 0.5f;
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
			// the collision midpoint, placed at its pattern instance nearest the view center
			const double mid_raw_x = first_x + delta_x * 0.5;
			const double mid_raw_y = first_y + delta_y * 0.5;
			const double mid_x =
				mid_raw_x + cloud_pattern_period * std::round((view_center_x - mid_raw_x) / cloud_pattern_period);
			const double mid_y =
				mid_raw_y + cloud_pattern_period * std::round((view_center_y - mid_raw_y) / cloud_pattern_period);
			const double distance = std::hypot(mid_x - view_center_x, mid_y - view_center_y);
			if (distance < best_distance)
			{
				best_distance = distance;
				best_x = mid_x;
				best_y = mid_y;
				best_extent = std::max(first.extent, second.extent);
			}
		}
	}
	m_flash_x = static_cast<float>(best_x);
	m_flash_y = static_cast<float>(best_y);
	m_flash_radius = static_cast<float>(best_extent * lightning_flash_cloud_scale);
}

void weather_system::draw_cloud_shadows(renderer& target)
{
	if (m_cloud_blobs.empty())
	{
		return;
	}
	if (m_flat_glow == nullptr)
	{
		m_flat_glow = make_flat_glow(target, flat_glow_texture_size);
	}
	const rect glow_source{0, 0, flat_glow_texture_size, flat_glow_texture_size};
	// the shadow tint: warm dark-yellow by day, cool blue by night, riding the same day curve as
	// the rest of the lighting (subtle on purpose - just enough color to give the coverage depth)
	const auto blend = [&](std::uint8_t day_channel, std::uint8_t night_channel)
	{
		return static_cast<std::uint8_t>(
			std::lround(night_channel + (day_channel - night_channel) * m_day_strength));
	};
	const color shadow_tint{blend(cloud_shadow_day.r, cloud_shadow_night.r),
	                        blend(cloud_shadow_day.g, cloud_shadow_night.g),
	                        blend(cloud_shadow_day.b, cloud_shadow_night.b), 0};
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
		// place every pattern instance whose art could touch the view
		const double first_kx =
			std::floor((m_view_left - cluster_extent - wrapped_x) / cloud_pattern_period);
		const double last_kx =
			std::floor((m_view_left + m_view_width + cluster_extent - wrapped_x) / cloud_pattern_period);
		const double first_ky =
			std::floor((m_view_top - cluster_extent - wrapped_y) / cloud_pattern_period);
		const double last_ky =
			std::floor((m_view_top + m_view_height + cluster_extent - wrapped_y) / cloud_pattern_period);
		for (double ky = first_ky; ky <= last_ky; ky += 1.0)
		{
			for (double kx = first_kx; kx <= last_kx; kx += 1.0)
			{
				const float center_x =
					static_cast<float>(wrapped_x + kx * cloud_pattern_period - m_view_left);
				const float center_y =
					static_cast<float>(wrapped_y + ky * cloud_pattern_period - m_view_top);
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
						*m_flat_glow, glow_source, center_x + puff.offset_x * grown - radius,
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
	const weather_tuning tuning = weather_tuning_at(m_weather01);
	const drop& d = m_drops[index];
	const float head_x = static_cast<float>(d.impact_x - m_view_left) + d.height * wind_shear;
	const float head_y = static_cast<float>(d.impact_y - m_view_top) - d.height;
	if (head_x < -tuning.streak_length || head_x > static_cast<float>(m_view_width) + tuning.streak_length
	    || head_y < -tuning.streak_length
	    || head_y > static_cast<float>(m_view_height) + tuning.streak_length)
	{
		return; // off-view this frame (the same cull the ground-level loop applied)
	}
	const int steps = static_cast<int>(tuning.streak_length);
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

void weather_system::draw_lightning_light(renderer& target)
{
	const flash_state state = flash_now();
	if (!state.active || state.radius_scale <= 0.0)
	{
		return;
	}
	if (m_flat_glow == nullptr)
	{
		m_flat_glow = make_flat_glow(target, flat_glow_texture_size);
	}
	// white added INTO the light layer: the scene under the wash is genuinely lit - night ambient
	// and cloud shadows wash out, the world brightens toward its own colors (the multiply ceiling)
	const auto alpha = static_cast<std::uint8_t>(
		std::clamp(lightning_light_alpha * state.brightness, 0.0, 255.0));
	const rect glow_source{0, 0, flat_glow_texture_size, flat_glow_texture_size};
	const float radius = m_flash_radius * static_cast<float>(state.radius_scale);
	target.draw_tinted_scaled_additive(
		*m_flat_glow, glow_source, static_cast<float>(m_flash_x - m_view_left) - radius,
		static_cast<float>(m_flash_y - m_view_top) - radius * ripple_squash, radius * 2.0f,
		radius * ripple_squash * 2.0f, color{255, 255, 255, alpha});
}

void weather_system::draw_lightning_kicker(renderer& target)
{
	const flash_state state = flash_now();
	// the white-out only lives through the BRIGHT phase: as the light dims toward the residual the
	// kicker is already gone, leaving the light-layer glow as the lingering lit patch
	const double over = (state.brightness - lightning_residual_brightness)
	    / (1.0 - lightning_residual_brightness);
	if (!state.active || state.radius_scale <= 0.0 || over <= 0.0)
	{
		return;
	}
	if (m_flat_glow == nullptr)
	{
		m_flat_glow = make_flat_glow(target, flat_glow_texture_size);
	}
	const auto alpha =
		static_cast<std::uint8_t>(std::clamp(lightning_kicker_alpha * over * over, 0.0, 255.0));
	const rect glow_source{0, 0, flat_glow_texture_size, flat_glow_texture_size};
	const float radius = m_flash_radius * static_cast<float>(state.radius_scale);
	target.draw_tinted_scaled_additive(
		*m_flat_glow, glow_source, static_cast<float>(m_flash_x - m_view_left) - radius,
		static_cast<float>(m_flash_y - m_view_top) - radius * ripple_squash, radius * 2.0f,
		radius * ripple_squash * 2.0f, color{255, 255, 255, alpha});
}

double weather_system::ambient_gloom() const
{
	// cloud cover and storm gloom stack, capped well below blackout - the scene must stay playable
	constexpr double gloom_cap = 0.35;
	const double total = cloud_tuning_at(m_clouds01).gloom + weather_tuning_at(m_weather01).gloom;
	return std::min(total, gloom_cap);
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
	light.radius_y = light.radius_x * ripple_squash; // the same ellipse the wash lights
	light.strength = lightning_shadow_opacity * state.brightness;
	return light;
}

} // namespace hb::client
