#include "in_game_screen.h"

#include "angles.h"
#include "snow_core.h"
#include "world_assets.h" // the grass and water tables

#include <algorithm>
#include <cmath>

#ifdef DEF_CLAUDE_TESTING
#include "dev_directory.h"
#endif

// The in-game screen's ground snow (HB-0905): the depth source, the look, the light it shades against, the blades'
// burial and frost, and the draw straight after the ground (the call site is in in_game_screen.cpp's render). Members
// declared in in_game_screen.h.

namespace hb::client
{
	namespace
	{
		constexpr double light_direction_floor = 1e-6; // a projection this short gives no direction (the light overhead)
	}

	double in_game_screen::snow_depth() const
	{
		// the server's map weather feeds this once it sends a depth (snow.md sect. 3, phase 2); until then none
#ifdef DEF_CLAUDE_TESTING
		return std::clamp(static_cast<double>(m_context.game.debug_snow_depth), 0.0, 1.0);
#else
		return 0.0;
#endif
	}

	void in_game_screen::snow_light(double& theta, bool& sun)
	{
		// the shadow system's light: a caster's shadow falls away from it, so the light lies the other way
		const double centre_x = m_camera.to_world_x(m_camera.view_width() / 2);
		const double centre_y = m_camera.to_world_y(m_camera.view_height() / 2);
		const shadow_projection projection = m_light.projection_at(centre_x, centre_y);
		if (projection.strength > 0.0f
		    && std::hypot(projection.x_per_height, projection.y_per_height) > light_direction_floor)
		{
			const double degrees = std::atan2(-projection.y_per_height, -projection.x_per_height) * degrees_per_radian;
			m_snow_theta = std::fmod(degrees + full_circle_degrees, full_circle_degrees);
		}
		theta = m_snow_theta;
		const double day = m_light.time_strength();
		sun = day >= (1.0 - day) * light_moon_shadow_opacity;
	}

	void in_game_screen::draw_snow(renderer& target)
	{
		// indoor and dungeon maps have no sky, so no snow
		const double level = m_map_light == map_environment::map_light::cycle ? snow_depth() : 0.0;
#ifdef DEF_CLAUDE_TESTING
		if (!m_snow_look.is_loaded())
		{
			m_snow_look.load(m_context.asset_root / dev_directory / snow_look_local_file);
		}
		const snow_look& look = m_snow_look.look();
#else
		const snow_look look{};
#endif
		prepare_snow_caps(target, level, look);
		// the blades: buried under the snow in steps (each a rebake), frosted where they poke through
		snow_core::burial burial{};
		if (level > 0.0)
		{
			burial.level = std::round(level / snow_field::burial_bake_step) * snow_field::burial_bake_step;
			burial.depth_px = look.depth_px;
			burial.drift_strength = look.drift_strength;
			burial.drift_scale = look.drift_scale;
			burial.threshold = look.threshold;
			burial.cover_px = look.cover_px;
			burial.seed = snow_core::map_seed(m_map_name);
		}
		m_grass.set_snow(burial);
		m_grass.set_frost(static_cast<float>(look.frost
		                                     * snow_core::ease(burial.level * look.depth_px / snow_core::visible_px)));
		if (!m_map_ready || (level <= 0.0 && !m_snow.is_loaded()))
		{
			return; // no snow yet on this map: no tables, no field
		}
		if (!m_snow.is_loaded())
		{
			m_context.world.ensure_grass_table(m_context.archives);
			m_context.world.ensure_water_table(m_context.archives);
			m_snow.reset(m_map, m_map_name, m_context.world.grass_table, m_context.world.water_table, &m_water, m_grass);
		}
		snow_field::params chosen{};
		chosen.level = level;
		// the thin blanket grows with the map's snow depth, to its full depth at the peak hold level
		chosen.blanket = look.blanket * std::min(1.0, level / std::max(snow_depth_epsilon, snow_peak_depth));
		chosen.intensity = m_context.graphics.snow_intensity;
		snow_light(chosen.theta, chosen.sun);
		chosen.look = look;
		m_snow.set_params(chosen);
		if (m_snow.prepare(target, m_camera.origin_x(), m_camera.origin_y()))
		{
			m_snow.draw(target);
		}
	}

	void in_game_screen::prepare_snow_caps(renderer& target, double level, const snow_look& look)
	{
		snow_caps::params chosen{};
		if (level > 0.0)
		{
			if (!m_snow_caps.is_loaded())
			{
				m_snow_caps.load(m_context.archives.read_data(snow_caps::data_entry));
			}
			chosen.level = level;
			snow_light(chosen.theta, chosen.sun);
			// the same light steps as the ground snow, so a slow sun re-shades the caps every few minutes, not every frame
			chosen.theta = std::fmod(std::round(chosen.theta / snow_field::theta_bake_step) * snow_field::theta_bake_step
			                         + full_circle_degrees,
			                         full_circle_degrees);
			chosen.flat = m_context.graphics.snow_intensity < snow_field::flat_intensity_below;
			chosen.look = look;
		}
		m_snow_caps.set_params(chosen);
		m_snow_caps.prepare(target);
	}

	void in_game_screen::draw_snow_cap(renderer& target, const map_object& object, sprite& art, std::size_t frame,
	                                   int anchor_x, int anchor_y, std::uint8_t alpha)
	{
		if (object.is_stump() || frame >= art.get_frame_count())
		{
			return;
		}
		const hb::shared::sprite_sheet::sprite_frame shown = art.get_frame(frame);
		if (shown.logical_width() != shown.width || shown.logical_height() != shown.height)
		{
			return; // HD-baked art: not the px the painter painted
		}
		const snow_caps::drawable cap = m_snow_caps.cap_of(object.display_id, shown.width, shown.height);
		if (cap.pixels == nullptr)
		{
			return;
		}
		// sprite::draw puts the frame's top-left at anchor + pivot; the cap's rect sits against that
		const rect source{0, 0, cap.width, cap.height};
		const int x = anchor_x + shown.pivot_x + cap.left;
		const int y = anchor_y + shown.pivot_y + cap.top;
		if (alpha >= opaque_alpha)
		{
			target.draw(*cap.pixels, source, x, y);
		}
		else
		{
			target.draw_tinted(*cap.pixels, source, x, y, color{untinted_color.r, untinted_color.g, untinted_color.b, alpha});
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void in_game_screen::snow_look_watch(double step_seconds)
	{
		if (!m_snow_look.is_loaded())
		{
			return;
		}
		m_snow_look_poll_seconds += step_seconds;
		if (m_snow_look_poll_seconds < snow_look_poll_interval_seconds)
		{
			return;
		}
		m_snow_look_poll_seconds = 0.0;
		static_cast<void>(m_snow_look.poll()); // a new look reaches the snow at the next frame's set_params
	}
#endif
}
