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
#ifdef DEF_CLAUDE_TESTING
		// Settings > Debug's slider overrides the server while above 0; at 0 the server's depth shows
		const double debug_depth = std::clamp(static_cast<double>(m_context.game.debug_snow_depth), 0.0, 1.0);
		if (debug_depth > 0.0)
		{
			return debug_depth;
		}
#endif
		return m_snow_published_depth;
	}

	void in_game_screen::set_snow_target(double depth01, bool snap)
	{
		depth01 = std::clamp(depth01, 0.0, 1.0);
		if (snap || !m_snow_depth_known)
		{
			// a map just entered (or its first value): shown at once, nothing to glide from
			m_snow_target_depth = depth01;
			m_snow_glide_from = depth01;
			m_snow_shown_depth = depth01;
			m_snow_published_depth = depth01;
			m_snow_glide_elapsed = snow_depth_glide_seconds;
			m_snow_publish_countdown = 0.0;
			m_snow_depth_known = true;
			return;
		}
		if (std::abs(depth01 - m_snow_target_depth) < snow_depth_change_epsilon)
		{
			return;
		}
		// a push mid-glide retargets from where the snow is now
		m_snow_glide_from = m_snow_shown_depth;
		m_snow_target_depth = depth01;
		m_snow_glide_elapsed = 0.0;
	}

	void in_game_screen::advance_snow_depth(double step_seconds)
	{
		if (m_snow_glide_elapsed >= snow_depth_glide_seconds)
		{
			return;
		}
		m_snow_glide_elapsed = std::min(snow_depth_glide_seconds, m_snow_glide_elapsed + step_seconds);
		const double progress = m_snow_glide_elapsed / snow_depth_glide_seconds;
		m_snow_shown_depth = m_snow_glide_from + (m_snow_target_depth - m_snow_glide_from) * progress;
		m_snow_publish_countdown -= step_seconds;
		if (m_snow_publish_countdown <= 0.0 || progress >= 1.0)
		{
			// the bakes take a new depth at most once a publish interval, and the exact target when the glide ends
			m_snow_published_depth = progress >= 1.0 ? m_snow_target_depth : m_snow_shown_depth;
			m_snow_publish_countdown = snow_depth_publish_seconds;
		}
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

	const snow_look& in_game_screen::current_snow_look()
	{
#ifdef DEF_CLAUDE_TESTING
		if (!m_snow_look.is_loaded())
		{
			m_snow_look.load(m_context.asset_root / dev_directory / snow_look_local_file);
		}
		return m_snow_look.look();
#else
		static const snow_look compiled{};
		return compiled;
#endif
	}

	void in_game_screen::collect_snow_walkers(double extra_seconds, double frame_seconds)
	{
		m_snow_clock += frame_seconds;
		const bool on = m_map_ready && m_snow.marks_on();
		double theta = 0.0;
		bool sun = true;
		snow_light(theta, sun);
		m_snow_walkers.begin_frame(m_snow, current_snow_look(), m_snow_clock, on,
		                           m_context.graphics.snow_intensity < snow_walkers::footprint_thin_below, !sun);
		if (on)
		{
			for (const draw_item& item : m_draw_items)
			{
				// the grass presses' set: a body that casts a shadow, standing (an invisible one leaves no mark either)
				if (item.entity == nullptr || !item.status_casts_shadow || item.draw_band == corpse_draw_band)
				{
					continue;
				}
				entity_renderer& compositor = item.is_creature ? m_context.creatures : m_context.entities;
				compositor.leg_layers(*item.entity, worn_of(item), m_snow_leg_layers);
				const world_point anchor = entity_render_center(*item.entity, extra_seconds, tile_pixels);
				m_snow_walkers.walk(item.entity->id(), *item.entity, item.is_creature, anchor.x, anchor.y,
				                    m_snow_leg_layers);
			}
		}
		m_snow_walkers.end_frame();
	}

	void in_game_screen::draw_snow(renderer& target)
	{
		// indoor and dungeon maps have no sky, so no snow
		const double level = m_map_light == map_environment::map_light::cycle ? snow_depth() : 0.0;
		const snow_look& look = current_snow_look();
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
			m_snow_banks_dirty = true; // the new field holds no banks yet
		}
		if (level > 0.0)
		{
			update_snow_banks();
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
			m_snow.paint_marks(target, m_snow_clock);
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
			if (!m_snow_caps.bases_loaded())
			{
				m_snow_caps.load_bases(m_context.archives.read_data(snow_bases::data_entry));
				m_snow_banks_dirty = true;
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

	snow_caps::placement in_game_screen::snow_placement(const map_object& object,
	                                                    const hb::shared::sprite_sheet::sprite_frame& shown)
	{
		snow_caps::placement where{};
		where.display_id = object.display_id;
		where.art_width = shown.width;
		where.art_height = shown.height;
		where.pivot_x = shown.pivot_x - object_anchor_offset;
		where.pivot_y = shown.pivot_y - object_anchor_offset;
		where.footprint = object.footprint;
		return where;
	}

	void in_game_screen::draw_object_snow(renderer& target, const map_object& object, sprite& art, std::size_t frame,
	                                      int anchor_x, int anchor_y, std::uint8_t alpha, bool tinted)
	{
		// a stump wears its tree's snow nowhere: its art is not the tree's
		if (object.is_stump() || frame >= art.get_frame_count())
		{
			return;
		}
		const hb::shared::sprite_sheet::sprite_frame shown = art.get_frame(frame);
		if (shown.logical_width() != shown.width || shown.logical_height() != shown.height)
		{
			return; // HD-baked art: not the px the painter painted
		}
		// sprite::draw puts the frame's top-left at anchor + pivot; each layer's rect sits against that
		const auto draw_layer = [&](const snow_caps::drawable& layer)
		{
			if (layer.pixels == nullptr)
			{
				return;
			}
			const rect source{0, 0, layer.width, layer.height};
			const int x = anchor_x + shown.pivot_x + layer.left;
			const int y = anchor_y + shown.pivot_y + layer.top;
			if (alpha >= opaque_alpha)
			{
				target.draw(*layer.pixels, source, x, y);
			}
			else
			{
				target.draw_tinted(*layer.pixels, source, x, y,
				                   color{untinted_color.r, untinted_color.g, untinted_color.b, alpha});
			}
		};
		if (!tinted)
		{
			draw_layer(m_snow_caps.cap_of(object.display_id, shown.width, shown.height));
		}
		// the mound stands in front of the object's foot, so it draws over the cap's lowest edge too
		draw_layer(m_snow_caps.lip_of(snow_placement(object, shown)));
	}

	void in_game_screen::update_snow_banks()
	{
		if (m_snow_banks_retry_frames > 0)
		{
			--m_snow_banks_retry_frames;
			if (m_snow_banks_retry_frames == 0)
			{
				m_snow_banks_dirty = true;
			}
		}
		if (!m_snow_banks_dirty || !m_snow.is_loaded() || !m_snow_caps.bases_loaded())
		{
			return;
		}
		m_snow_banks_dirty = false;
		bool unmeasured = false;
		std::vector<snow_field::bank_column> columns;
		for (const auto& [object_id, object] : m_map_objects)
		{
			if (object.is_stump())
			{
				continue;
			}
			const object_art_ref ref = object_art_of(object.display_id);
			const hb::shared::sprite_sheet::sprite_frame shown = ref.art->get_frame(ref.frame);
			if (shown.width == 0 || shown.height == 0)
			{
				unmeasured = true; // its art is not loaded yet
				continue;
			}
			if (shown.logical_width() != shown.width || shown.logical_height() != shown.height)
			{
				continue;
			}
			const snow_caps::placement where = snow_placement(object, shown);
			const snow_bases::object_base* base = m_snow_caps.base_of(where);
			if (base == nullptr)
			{
				continue;
			}
			// the art's top-left in world px, as draw_world_sprites places it
			const int art_x = object.tile_x * tile_pixels + where.pivot_x;
			const int art_y = object.tile_y * tile_pixels + where.pivot_y;
			const auto shade = static_cast<float>(base->art->bank_shade);
			for (std::size_t c = 0; c < base->bottom.size(); ++c)
			{
				if (base->bottom[c] >= 0)
				{
					columns.push_back({art_x + base->left + static_cast<int>(c), art_y + base->bottom[c], shade});
				}
			}
		}
		if (unmeasured)
		{
			m_snow_banks_retry_frames = snow_banks_retry_interval;
		}
		// the objects come in hash order: sorted, an unchanged map hands over an equal list and re-bakes nothing
		std::ranges::sort(columns, [](const snow_field::bank_column& a, const snow_field::bank_column& b)
		{
			return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.shade < b.shade;
		});
		m_snow.set_banks(columns);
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
