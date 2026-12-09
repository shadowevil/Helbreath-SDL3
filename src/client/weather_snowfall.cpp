#include "weather.h"

#include "angles.h"
#include "asset_archives.h"
#include "snow_core.h" // ease: the float's calm near the ground

#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <string>

// HB-0905: the weather's snowfall - the rain's precipitation level, view and landing rule, drawn as the approved snow
// painter's flakes (src/tools/snow_painter/snowfall.js). Members declared in weather.h.

namespace hb::client
{
	namespace
	{
		constexpr double channel_max = 255.0;
		constexpr float half_turn_chance = 0.5f; // a spiral turns either way

		// JavaScript's Math.round (halves toward +infinity), so the port lands on the painter's pixels
		[[nodiscard]] int js_round(double value)
		{
			return static_cast<int>(std::floor(value + 0.5));
		}

		[[nodiscard]] std::uint8_t to_alpha(double share)
		{
			return static_cast<std::uint8_t>(std::lround(std::clamp(share, 0.0, 1.0) * channel_max));
		}

		constexpr int settle_mark_pixels = 1; // snowfall.js fillRect(.., 1, 1)
		// the size steps (indices into flake_sizes), largest first
		constexpr int step_index_large = 3;
		constexpr int step_index_medium = 2;
		constexpr int step_index_small = 1;
		constexpr int step_index_speck = 0;
	}

	void weather_system::set_snowfall(bool falls)
	{
		if (falls == m_snowing)
		{
			return;
		}
		m_snowing = falls;
		if (m_snowing)
		{
			m_drops.clear(); // the ripples and specks already down fade out on their own
			return;
		}
		m_flakes.clear();
		m_flakes_started = false;
		m_drops.resize(static_cast<std::size_t>(m_tuning.drop_count));
		for (drop& d : m_drops)
		{
			reseed_drop(d, true);
		}
	}

	void weather_system::set_snow_intensity(double intensity01)
	{
		m_snow_intensity = std::clamp(intensity01, 0.0, 1.0);
	}

	void weather_system::set_snow_light(double theta_degrees, bool sun)
	{
		m_snow_theta_degrees = theta_degrees;
		m_snow_sun = sun;
	}

	void weather_system::load_flake_art(renderer& target, const asset_archives& archives)
	{
		if (m_flake_art_tried)
		{
			return;
		}
		m_flake_art_tried = true;
		loaded_sprite art = archives.load_sprite(flake_art_path);
		const std::size_t per_design = static_cast<std::size_t>(flake_frames_per_design);
		if (art.empty() || art.frames.empty() || art.frames.size() % per_design != 0)
		{
			log::warning("weather: '{}' is missing or not {} frames per design - no snowflakes fall", flake_art_path,
			             per_design);
			return;
		}
		for (std::size_t i = 0; i < art.frames.size(); ++i)
		{
			const int size = flake_sizes[i % flake_sizes.size()];
			if (art.frames[i].width != size || art.frames[i].height != size)
			{
				log::warning("weather: '{}' frame {} is {}x{}, the order wants {} px - no snowflakes fall",
				             flake_art_path, i, art.frames[i].width, art.frames[i].height, size);
				return;
			}
		}
		m_flake_sheet = target.create_texture(art.rgba.data(), art.width, art.height);
		if (m_flake_sheet == nullptr)
		{
			return;
		}
		m_flake_designs = static_cast<int>(art.frames.size() / per_design);
		m_flake_frames = std::move(art.frames);
	}

	weather_system::flake weather_system::spawn_flake(bool initial)
	{
		// snowfall.js spawn: the landing point inside the view, a little past every edge (the rain's margin)
		const double share = m_rng.range_real(-rain_spawn_margin, 1.0 + rain_spawn_margin);
		std::size_t tier = 0;
		while (tier < flake_tier_row_shares.size() && share >= flake_tier_row_shares[tier])
		{
			++tier;
		}
		flake f;
		double height = m_view_height / flake_height_scale
		                * m_rng.range_real(flake_spawn_height_share[0], flake_spawn_height_share[1]);
		if (initial)
		{
			height *= m_rng.range_real(0.0, 1.0); // a fresh fall spreads its arrivals (the rain's initial fill)
		}
		const auto between = [&](const std::array<float, 2>& range)
		{
			return static_cast<float>(m_rng.range_real(range[0], range[1]));
		};
		f.impact_x = static_cast<float>(m_view_left
		                                + m_view_width * m_rng.range_real(-rain_spawn_margin, 1.0 + rain_spawn_margin));
		f.impact_y = static_cast<float>(m_view_top + m_view_height * share);
		f.height = static_cast<float>(height);
		f.fall_speed = between(flake_fall_speed);
		f.hang_hz = between(flake_hang_hz);
		f.size_tier = flake_tier_sizes[tier];
		f.alpha = flake_tier_alphas[tier];
		f.design = m_rng.range(0, std::max(0, m_flake_designs - 1));
		f.spin = static_cast<float>(m_rng.range_real(0.0, two_pi));
		f.tumble_hz = between(flake_tumble_hz);
		f.sway_hz = between(flake_sway_hz);
		f.flutter_hz = between(flake_flutter_hz);
		if (m_rng.range_real(0.0, 1.0) < flake_spiral_share)
		{
			const float turn = m_rng.range_real(0.0, 1.0) < half_turn_chance ? -1.0f : 1.0f;
			f.spiral_hz = between(flake_spiral_hz) * turn;
		}
		f.phase = static_cast<float>(m_rng.range_real(0.0, two_pi));
		return f;
	}

	void weather_system::update_snowfall(double step_seconds, const ground_probe& walkable)
	{
		std::erase_if(m_settles, [&](settle_mark& s)
		{
			s.age_seconds += step_seconds;
			return s.age_seconds >= settle_mark_seconds;
		});
		if (!m_snowing)
		{
			return;
		}
		m_snow_clock += step_seconds;
		// snowfall.js step: the count follows the view's area, the precipitation level and the Snow intensity
		const double precipitation = m_flake_sheet != nullptr ? m_weather01 : 0.0;
		const double view_mpx = static_cast<double>(m_view_width) * m_view_height / pixels_per_mpx;
		const auto want = static_cast<std::size_t>(std::max(
			0, js_round(view_mpx * flake_density_per_mpx * precipitation
		                * (flake_min_density_share + (1.0 - flake_min_density_share) * m_snow_intensity))));
		while (m_flakes.size() < want)
		{
			m_flakes.push_back(spawn_flake(!m_flakes_started));
		}
		m_flakes_started = !m_flakes.empty();
		if (m_flakes.size() > want)
		{
			m_flakes.resize(want);
		}
		const double step = step_seconds;
		// the spawn box: where a landing point may be chosen (the view, a margin past every edge)
		const double box_left = m_view_left - m_view_width * rain_spawn_margin;
		const double box_right = m_view_left + m_view_width * (1.0 + rain_spawn_margin);
		const double box_top = m_view_top - m_view_height * rain_spawn_margin;
		const double box_bottom = m_view_top + m_view_height * (1.0 + rain_spawn_margin);
		for (flake& f : m_flakes)
		{
			// a flake falls for many seconds, so a camera that walks away would leave the view empty: one whose landing
			// point has left the box and that is not on screen re-spawns over the view (staggered, never a pop)
			if (f.impact_x < box_left || f.impact_x > box_right || f.impact_y < box_top || f.impact_y > box_bottom)
			{
				double view_x = 0.0;
				double view_y = 0.0;
				flake_view_point(f, view_x, view_y);
				if (view_x < -flake_cull_margin || view_y < -flake_cull_margin
				    || view_x > m_view_width + flake_cull_margin || view_y > m_view_height + flake_cull_margin)
				{
					f = spawn_flake(true);
					continue;
				}
			}
			const double hang = 1.0 + flake_hang_depth * std::sin(m_snow_clock * two_pi * f.hang_hz + f.phase);
			f.height -= static_cast<float>(f.fall_speed * hang * step);
			f.spin += static_cast<float>(f.tumble_hz * two_pi * step);
			if (f.height <= 0.0f)
			{
				// it lands where it chose; the mark keeps to walkable ground like the rain's splash
				if (walkable && walkable(f.impact_x, f.impact_y))
				{
					m_settles.push_back(settle_mark{f.impact_x, f.impact_y, f.alpha, 0.0});
				}
				f = spawn_flake(false);
			}
		}
	}

	void weather_system::flake_view_point(const flake& f, double& view_x, double& view_y) const
	{
		// the wind it has still to ride (the gust now, over the time left to fall) along the wind axis, plus the float
		// terms that calm to nothing at touchdown (snowfall.js offset)
		const double t = m_snow_clock;
		const double calm = snow_core::ease(f.height / flake_calm_height);
		const double wind = flake_wind_base + flake_wind_gust * std::sin(t * two_pi / flake_gust_period_seconds);
		const double ride = wind * f.height / f.fall_speed;
		const double sway = flake_sway_amplitude * std::sin(t * two_pi * f.sway_hz + f.phase)
		                    + flake_flutter_amplitude
		                          * std::sin(t * two_pi * f.flutter_hz + f.phase * flake_flutter_phase_scale);
		// the painter's axes (cos, sin) and (-cos, sin), mirrored: the wind runs (-cos, sin), the sway (cos, sin)
		static const double axis_cos = std::cos(flake_axis_degrees * radians_per_degree);
		static const double axis_sin = std::sin(flake_axis_degrees * radians_per_degree);
		double offset_x = ride * axis_cos + calm * sway * axis_cos;
		double offset_y = -ride * axis_sin + calm * sway * axis_sin;
		if (f.spiral_hz != 0.0f)
		{
			const double angle = t * two_pi * f.spiral_hz + f.phase;
			offset_x += calm * flake_spiral_radius * std::cos(angle);
			offset_y += calm * flake_spiral_radius * std::sin(angle) * flake_level_squash;
		}
		view_x = f.impact_x + offset_x - m_view_left;
		view_y = f.impact_y + offset_y - f.height * flake_height_scale - m_view_top;
	}

	void weather_system::draw_flake(renderer& target, const flake& f) const
	{
		if (m_flake_sheet == nullptr)
		{
			return;
		}
		double view_x = 0.0;
		double view_y = 0.0;
		flake_view_point(f, view_x, view_y);
		const int screen_x = js_round(view_x);
		const int screen_y = js_round(view_y);
		// the size steps down 12 -> 6 -> 3 -> 1 px as it nears the ground, never past its landing row's largest
		const int step_index = f.height > flake_step_large    ? step_index_large
		                       : f.height > flake_step_medium ? step_index_medium
		                       : f.height > flake_step_small  ? step_index_small
		                                                      : step_index_speck;
		const auto size_index = static_cast<std::size_t>(std::min(f.size_tier, step_index));
		const std::size_t body_index = static_cast<std::size_t>(f.design * flake_frames_per_design) + size_index;
		const hb::shared::sprite_sheet::sprite_frame& body = m_flake_frames[body_index];
		const hb::shared::sprite_sheet::sprite_frame& glint = m_flake_frames[body_index + flake_sizes.size()];
		// a tumble squashes it by row drop; it lies level at landing
		const double calm = snow_core::ease(f.height / flake_calm_height);
		const double tumble =
			1.0 - (1.0 - flake_level_squash) * (calm * (half + half * std::cos(f.spin)) + (1.0 - calm));
		const bool squashes = flake_sizes[size_index] >= flake_squash_from_size;
		const int body_height = std::max(1, js_round(body.height * (squashes ? tumble : 1.0)));
		const rect body_source{body.x, body.y, body.width, body.height};
		const color body_tint{untinted_color.r, untinted_color.g, untinted_color.b, to_alpha(f.alpha)};
		// scale-ok: the approved tumble squash (snowfall.js), whole rows on a nearest-sampled sheet
		target.draw_tinted_scaled(*m_flake_sheet, body_source, static_cast<float>(screen_x - (body.width >> 1)),
		                          static_cast<float>(screen_y - (body_height >> 1)), static_cast<float>(body.width),
		                          static_cast<float>(body_height), body_tint);
		// the glint flashes as a facet faces the light (six-fold: every 60 deg); dimmer under the moon
		const double gain = m_snow_sun ? 1.0 : flake_moon_glint;
		const double light = m_snow_theta_degrees * radians_per_degree;
		const double flash =
			std::pow(std::max(0.0, std::cos(flake_facets * (f.spin - light))), flake_glint_power) * gain;
		if (flash <= flake_glint_floor)
		{
			return;
		}
		const int glint_height = std::max(1, js_round(static_cast<double>(glint.height) * body_height / body.height));
		const rect glint_source{glint.x, glint.y, glint.width, glint.height};
		const color glint_tint{untinted_color.r, untinted_color.g, untinted_color.b,
		                       to_alpha(std::min(1.0, flash) * flake_glint_alpha)};
		// scale-ok: the glint follows the body's tumble squash, whole rows, nearest
		target.draw_tinted_scaled_additive(*m_flake_sheet, glint_source,
		                                   static_cast<float>(screen_x - (glint.width >> 1)),
		                                   static_cast<float>(screen_y - (glint_height >> 1)),
		                                   static_cast<float>(glint.width), static_cast<float>(glint_height), glint_tint);
	}

	void weather_system::draw_settle_marks(renderer& target) const
	{
		// the faint mark where a flake landed, fading over settle_mark_seconds
		for (const settle_mark& s : m_settles)
		{
			const double fade = settle_mark_alpha * s.alpha * (1.0 - s.age_seconds / settle_mark_seconds);
			target.fill_rect(rect{js_round(s.x - m_view_left), js_round(s.y - m_view_top), settle_mark_pixels,
			                      settle_mark_pixels},
			                 color{untinted_color.r, untinted_color.g, untinted_color.b, to_alpha(fade)});
		}
	}
}
