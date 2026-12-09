#include "weather.h"

#include "ui_effects.h" // make_ring / make_cloud_puff / make_shaft, and the shared glow_falloff profile

#include "shared/util/claude_testing.h" // DEF_CLAUDE_TESTING - the strike-placement debug line only
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace hb::client
{

	double weather_system::lerp(double from, double to, double amount)
	{
		return from + (to - from) * amount;
	}

	std::uint8_t weather_system::blend_day_night(std::uint8_t day_channel, std::uint8_t night_channel,
	                                             double day_strength)
	{
		return static_cast<std::uint8_t>(
			std::lround(night_channel + (day_channel - night_channel) * day_strength));
	}

	color weather_system::blend_day_night(const color& day, const color& night, double day_strength)
	{
		return color{blend_day_night(day.r, night.r, day_strength),
		             blend_day_night(day.g, night.g, day_strength),
		             blend_day_night(day.b, night.b, day_strength), 0};
	}

	weather_tuning weather_system::weather_tuning_at(double level01)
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

	cloud_tuning weather_system::cloud_tuning_at(double level01)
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

	double weather_system::level_for_cloud_count(double count)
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

	// ONE function for both pattern-space consumers: a missed copy would quietly disagree about neighbours.
	double weather_system::wrap_delta(double delta)
	{
		constexpr double half_period = cloud_pattern_period / 2.0;
		delta = std::fmod(delta + half_period, static_cast<double>(cloud_pattern_period));
		if (delta < 0.0)
		{
			delta += cloud_pattern_period;
		}
		return delta - half_period;
	}

	double weather_system::wrap_pattern(double raw)
	{
		return raw - cloud_pattern_period * std::floor(raw / cloud_pattern_period);
	}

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
		m_tuning = weather_tuning_at(m_weather01);
		// growth joins mid-air and shrink truncates, so a sliding level never visibly resets the rain; snow keeps no
		// drops (its flakes count themselves each frame)
		const std::size_t old_count = m_drops.size();
		m_drops.resize(m_snowing ? 0 : static_cast<std::size_t>(m_tuning.drop_count));
		for (std::size_t i = old_count; i < m_drops.size(); ++i)
		{
			reseed_drop(m_drops[i], true);
		}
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
		// the impact lands within the CURRENT view, a little past every edge, skewed toward the windward side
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
			d.height = static_cast<float>(d.height * m_rng.range_real(initial_fill_min_fraction, 1.0));
		}
		d.speed_scale =
			static_cast<float>(m_rng.range_real(1.0 - drop_speed_jitter, 1.0 + drop_speed_jitter));
	}

	void weather_system::seed_cloud_field()
	{
		// the FULL dense-sky population, positioned once; cluster i materializes as the level passes its threshold
		const int field_size = cloud_tunings[cloud_density_count - 1].cluster_count;
		m_cloud_blobs.clear();
		m_cloud_blobs.resize(static_cast<std::size_t>(field_size));
		int index = 0;
		for (cloud& cluster : m_cloud_blobs)
		{
			cluster.base_x = static_cast<float>(m_rng.range_real(0.0, cloud_pattern_period));
			cluster.base_y = static_cast<float>(m_rng.range_real(0.0, cloud_pattern_period));
			cluster.drift_scale = static_cast<float>(m_rng.range_real(cloud_drift_scale_min, cloud_drift_scale_max));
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
				puff.alpha_scale = static_cast<float>(m_rng.range_real(puff_alpha_scale_min, 1.0));
				// the farthest any puff's rim reaches (sizes the collision test and this cloud's lightning)
				cluster.extent = std::max(
					cluster.extent, std::hypot(puff.offset_x, puff.offset_y) + puff.radius);
			}
		}
		// the shaft candidates are laid down independently, then measured against whatever cloud is over them
		m_shafts.resize(static_cast<std::size_t>(shaft_count));
		for (light_shaft& shaft : m_shafts)
		{
			shaft.base_x = static_cast<float>(m_rng.range_real(0.0, cloud_pattern_period));
			shaft.base_y = static_cast<float>(m_rng.range_real(0.0, cloud_pattern_period));
			shaft.width = static_cast<float>(m_rng.range_real(shaft_width_min, shaft_width_max));
			shaft.phase = static_cast<float>(m_rng.range_real(0.0, two_pi));
		}
	}

	float weather_system::cloud_presence(const cloud& cluster) const
	{
		// smoothstepped across the band above the threshold: it grows in and dissolves out IN PLACE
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
			m_tuning.ripple_radius * static_cast<float>(m_rng.range_real(ripple_size_min, ripple_size_max));
		m_ripples.push_back(born);
		for (int i = 0; i < m_tuning.speck_count; ++i)
		{
			speck s;
			s.x = world_x;
			s.y = world_y;
			// specks kick up and out; the wind keeps them drifting the same way as the rain
			s.velocity_x = static_cast<float>(
				m_rng.range_real(-speck_launch_speed, speck_launch_speed * speck_forward_share));
			s.velocity_y = -static_cast<float>(
				m_rng.range_real(speck_launch_speed * speck_min_up_share, speck_launch_speed));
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
		update_snowfall(step_seconds, walkable);
		// each drop closes on its WORLD impact point, splashes on walkable ground, and respawns over the view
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
				m_flash_age_seconds = flash_idle;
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
		// still born where clouds collide: every colliding pair's midpoint in the ring is a candidate, and one
		// is DRAWN AT RANDOM (the nearest pair repeated for strikes running, and no pair pinned the player)
		const double view_center_x = m_view_left + m_view_width * half;
		const double view_center_y = m_view_top + m_view_height * half;
		// the ring, off the view's half-diagonal so it tracks the camera zoom
		const double view_reach =
			std::hypot(static_cast<double>(m_view_width), static_cast<double>(m_view_height)) * half;
		const double near_limit = view_reach * lightning_near_exclusion_fraction;
		const double far_limit = view_reach * lightning_far_reach_fraction;
		const double restrike_exclusion = view_reach * lightning_restrike_exclusion_fraction;
		// far enough from the last bolt to read as a different one (vacuously true for a storm's first)
		const auto clears_last_strike = [this, restrike_exclusion](double x, double y)
		{
			return !m_has_last_strike
			       || std::hypot(x - m_last_strike_x, y - m_last_strike_y) >= restrike_exclusion;
		};
		const double drift = m_drift_seconds * cloud_drift_speed;
		// a plain local: this runs once per strike, every 6-16 s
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
				// the midpoint's pattern instance nearest the view centre - the only one that could be on screen
				const double mid_raw_x = first_x + delta_x * half;
				const double mid_raw_y = first_y + delta_y * half;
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
		double strike_extent = cluster_max_extent;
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
			// no qualifying collision (a thin storm): scatter on the ring, re-rolling off the last bolt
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
		build_strike_path();
	}

	void weather_system::build_strike_path()
	{
		// midpoint displacement from a leaning top: the early passes set the bolt's lean, the late ones roughen it
		const double lean = m_rng.range_real(-strike_lean_max, strike_lean_max);
		m_strike_path.clear();
		m_strike_path.push_back(world_point{m_flash_x + lean, m_flash_y - strike_channel_height});
		m_strike_path.push_back(world_point{m_flash_x, m_flash_y});
		// a plain local: this runs once per strike, every 6-16 s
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
				// along the segment's own perpendicular, so the kink crosses the bolt's direction of travel
				const double offset = m_rng.range_real(-jitter, jitter);
				broken.push_back(world_point{(a.x + b.x) * half - dy / length * offset,
				                             (a.y + b.y) * half + dx / length * offset});
			}
			broken.push_back(m_strike_path.back());
			m_strike_path.swap(broken);
		}
	}

	double weather_system::cloud_altitude_pixels()
	{
		return cloud_deck_altitude_pixels;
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
		// as an occluder the colour goes: the mask multiplies, so what remains keeps the sky's own colour
		const color shadow_tint = mode == cloud_mode::occlude
		                              ? occluder_tint
		                              : blend_day_night(cloud_shadow_day, cloud_shadow_night, m_day_strength);
		const float shadow_alpha = cloud_tuning_at(m_clouds01).shadow_alpha;
		const double drift = m_drift_seconds * cloud_drift_speed;
		for (const cloud& cluster : m_cloud_blobs)
		{
			const float presence = cloud_presence(cluster);
			if (presence <= 0.0f)
			{
				continue; // above the current cover level - not materialized
			}
			// the drifted position, wrapped into pattern space (the wind blows down-left, like the rain)
			const double raw_x = cluster.base_x - drift * cluster.drift_scale;
			const double raw_y = cluster.base_y + drift * cluster.drift_scale * wind_shear;
			const double wrapped_x = wrap_pattern(raw_x);
			const double wrapped_y = wrap_pattern(raw_y);
			// cull in CLOUD space (view - offset): culling the raw view dropped clouds whose shadow was on
			// screen (user report)
			const double cull_left = m_view_left - static_cast<double>(ground_offset_x);
			const double cull_top = m_view_top - static_cast<double>(ground_offset_y);
			// ceil the lower bound and floor the upper, or one extra column and row are drawn every frame
			const double first_kx = std::ceil((cull_left - cluster_max_extent - wrapped_x) / cloud_pattern_period);
			const double last_kx =
				std::floor((cull_left + m_view_width + cluster_max_extent - wrapped_x) / cloud_pattern_period);
			const double first_ky = std::ceil((cull_top - cluster_max_extent - wrapped_y) / cloud_pattern_period);
			const double last_ky =
				std::floor((cull_top + m_view_height + cluster_max_extent - wrapped_y) / cloud_pattern_period);
			for (double ky = first_ky; ky <= last_ky; ky += 1.0)
			{
				for (double kx = first_kx; kx <= last_kx; kx += 1.0)
				{
					// the shadow lands where the sun puts it, offset from its cloud through the day
					const float center_x =
						static_cast<float>(wrapped_x + kx * cloud_pattern_period - m_view_left) + ground_offset_x;
					const float center_y =
						static_cast<float>(wrapped_y + ky * cloud_pattern_period - m_view_top) + ground_offset_y;
					// a materializing cloud grows and its shadow deepens on the same presence
					const float grown = cloud_min_scale + (1.0f - cloud_min_scale) * presence;
					for (const cloud_puff& puff : cluster.puffs)
					{
						// overlapping puffs union into one lumpy shape, deepening a little where they stack
						const float radius = puff.radius * grown;
						target.draw_tinted_scaled(
							*m_cloud_puff, glow_source, center_x + puff.offset_x * grown - radius,
							center_y + puff.offset_y * grown - radius * cloud_squash, radius * 2.0f,
							radius * cloud_squash * 2.0f,
							color{shadow_tint.r, shadow_tint.g, shadow_tint.b,
						          static_cast<std::uint8_t>(std::clamp(
									  shadow_alpha * puff.alpha_scale * presence, 0.0f, channel_max_f))});
					}
				}
			}
		}
	}

	// MUST measure the puff actually drawn: the ELLIPSE (cloud_squash), the same falloff, and alpha-over
	// COMPOSITING rather than a sum. shadow_alpha is deliberately absent - this is geometry, not shade.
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
			// a CONSERVATIVE square box: a reject must never drop a puff that would have contributed
			if (std::abs(to_x) > cluster.extent || std::abs(to_y) > cluster.extent)
			{
				continue; // this cluster cannot reach the sample, whatever its puffs are doing
			}
			for (const cloud_puff& puff : cluster.puffs)
			{
				// the draw's destination rect, term for term
				const double radius_x = puff.radius * grown;
				const double radius_y = radius_x * cloud_squash;
				const double delta_x = to_x + puff.offset_x * grown;
				const double delta_y = to_y + puff.offset_y * grown;
				// 0 at the centre, 1 at the rim OF THAT ELLIPSE
				const double normalized = std::hypot(delta_x / radius_x, delta_y / radius_y);
				if (normalized >= 1.0)
				{
					continue; // outside the shape that gets drawn, so it contributes nothing
				}
				// the same profile and constants as make_cloud_puff, times the draw's per-puff alpha terms
				const auto contribution =
					static_cast<float>(glow_falloff(normalized, cloud_puff_core, cloud_puff_tail_power))
					* puff.alpha_scale * presence;
				// COMPOSITE, DO NOT SUM: what stacks is the transmittance, not the opacity
				coverage += contribution * (1.0f - coverage);
			}
		}
		// insurance against float drift only; the recurrence cannot leave 0..1
		return std::clamp(coverage, 0.0f, 1.0f);
	}

	void weather_system::draw_light_shafts(renderer& target, float ground_offset_x, float ground_offset_y,
	                                       float strength)
	{
		if (m_shafts.empty() || strength <= 0.0f)
		{
			return;
		}
		// no clouds means no shafts: an empty sky measures open everywhere, so shafts ramp in with the cover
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
		const color shaft_tint = blend_day_night(shaft_day, shaft_night, m_day_strength);
		// a shaft runs from its cloud (offset back, one altitude up) to the ground it lights, so it comes out
		// near-vertical at noon and raked at dawn with nothing angled by hand
		const auto altitude = static_cast<float>(cloud_altitude_pixels());
		const float run_x = ground_offset_x;
		const float run_y = ground_offset_y + altitude;
		const float run_length = std::hypot(run_x, run_y);
		if (run_length <= shaft_min_run)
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
			// a shaft rides the deck at the base drift; the clusters drift at their own scales, so beams sweep
			const double raw_x = shaft.base_x - drift;
			const double raw_y = shaft.base_y + drift * wind_shear;
			const double wrapped_x = wrap_pattern(raw_x);
			const double wrapped_y = wrap_pattern(raw_y);
			// cull in cloud space like the shadows, margined for a shaft's long reach
			const double cull_left = m_view_left - static_cast<double>(ground_offset_x);
			const double cull_top = m_view_top - static_cast<double>(ground_offset_y);
			const double margin = shaft_screen_length + shaft.width * shaft_ground_flare;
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
					// squared, so a shaft goes out decisively as cloud closes over it
					const float openness = (1.0f - coverage) * (1.0f - coverage);
					if (openness <= shaft_min_openness)
					{
						continue;
					}
					// a slow breath of its own: a perfectly steady beam reads as a painted triangle
					const auto breath = static_cast<float>(
						1.0 + shaft_breath_depth * std::sin(m_drift_seconds * shaft_breath_speed + shaft.phase));
					const float alpha = shaft_peak_alpha * openness * activity * strength * breath;
					if (alpha < shaft_min_alpha)
					{
						continue;
					}
					const auto ground_x =
						static_cast<float>(sample_x - m_view_left) + ground_offset_x;
					const auto ground_y = static_cast<float>(sample_y - m_view_top) + ground_offset_y;
					const float cloud_x = ground_x - dir_x * shaft_screen_length;
					const float cloud_y = ground_y - dir_y * shaft_screen_length;
					// it widens on the way down: the deck is finite, and the spread keeps it from reading flat
					const float top_half = shaft.width * half_f;
					const float base_half = top_half * shaft_ground_flare;
					// length along X, width along Y: TL/BL the cloud end, TR/BR the ground
					const quad_corners corner_xs{cloud_x - normal_x * top_half, ground_x - normal_x * base_half,
					                             ground_x + normal_x * base_half, cloud_x + normal_x * top_half};
					const quad_corners corner_ys{cloud_y - normal_y * top_half, ground_y - normal_y * base_half,
					                             ground_y + normal_y * base_half, cloud_y + normal_y * top_half};
					target.draw_quad_additive(
						*m_shaft_glow, shaft_source, corner_xs, corner_ys,
						color{shaft_tint.r, shaft_tint.g, shaft_tint.b,
					          static_cast<std::uint8_t>(std::clamp(alpha, 0.0f, channel_max_f))});
				}
			}
		}
	}

	void weather_system::draw_ground_splashes(renderer& target)
	{
		draw_settle_marks(target);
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
			const double life = r.age_seconds / ripple_lifetime_seconds; // 0 -> 1
			// grows as it fades
			const float radius =
				r.max_radius * static_cast<float>(ripple_start_scale + (1.0 - ripple_start_scale) * life);
			const auto alpha = static_cast<std::uint8_t>(std::lround(ripple_peak_alpha * (1.0 - life)));
			target.draw_tinted_scaled(*m_ripple_ring, ring_source, view_x(r.x) - radius,
			                          view_y(r.y) - radius * ripple_squash, radius * 2.0f,
			                          radius * ripple_squash * 2.0f,
			                          color{ripple_color.r, ripple_color.g, ripple_color.b, alpha});
		}
		for (const speck& s : m_specks)
		{
			const double life = s.age_seconds / speck_lifetime_seconds;
			const auto alpha = static_cast<std::uint8_t>(std::lround(speck_peak_alpha * (1.0 - life)));
			target.fill_rect(rect{static_cast<int>(std::lround(view_x(s.x))),
			                      static_cast<int>(std::lround(view_y(s.y))), speck_size_pixels,
			                      speck_size_pixels},
			                 color{speck_color.r, speck_color.g, speck_color.b, alpha});
		}
	}

	bool weather_system::falling_streak_impact(std::size_t index, float& world_x, float& world_y) const
	{
		if (m_snowing)
		{
			if (index >= m_flakes.size())
			{
				return false;
			}
			const flake& f = m_flakes[index];
			double view_x = 0.0;
			double view_y = 0.0;
			flake_view_point(f, view_x, view_y);
			if (view_x < -flake_cull_margin || view_y < -flake_cull_margin
			    || view_x > m_view_width + flake_cull_margin || view_y > m_view_height + flake_cull_margin)
			{
				return false; // off the view this frame: never queued
			}
			world_x = f.impact_x;
			world_y = f.impact_y;
			return true;
		}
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
		if (m_snowing)
		{
			if (index < m_flakes.size())
			{
				draw_flake(target, m_flakes[index]);
			}
			return;
		}
		if (index >= m_drops.size())
		{
			return;
		}
		// a short slanted line up-wind of its impact by its remaining fall, sliding toward a FIXED world spot
		const drop& d = m_drops[index];
		const float head_x = static_cast<float>(d.impact_x - m_view_left) + d.height * wind_shear;
		const float head_y = static_cast<float>(d.impact_y - m_view_top) - d.height;
		if (head_x < -m_tuning.streak_length
		    || head_x > static_cast<float>(m_view_width) + m_tuning.streak_length
		    || head_y < -m_tuning.streak_length
		    || head_y > static_cast<float>(m_view_height) + m_tuning.streak_length)
		{
			return; // off-view this frame
		}
		const int steps = static_cast<int>(m_tuning.streak_length);
		for (int i = 0; i < steps; i += streak_step_pixels)
		{
			const float t = static_cast<float>(i);
			const auto alpha = static_cast<std::uint8_t>(
				rain_streak_color.a - i * rain_streak_color.a / (steps > 0 ? steps : 1));
			target.fill_rect(rect{static_cast<int>(std::lround(head_x + t * wind_shear)),
			                      static_cast<int>(std::lround(head_y - t)), streak_dot_width, streak_dot_height},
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
		// the haze a downpour puts between you and everything, read from the cached tuning. The cap cannot bind
		// today (the table tops out at 0.24); it guards a hand retune of the TABLE against a blackout.
		constexpr double gloom_cap = 0.35;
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
