#include "in_game_screen.h"
#include "world_colors.h"

#include "angles.h"
#include "ui_slots.h"
#include "frame_timing.h" // gated internally by DEF_CLAUDE_TESTING
#include "graphics_settings.h"
#include "lang.h"
#include "renderer.h"
#include "sprite.h"

#include "shared/game/tile_flags.h"
#include "shared/game/tile_geometry.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

// The in-game screen's debug overlays: shadow modes, path / grid / tint / overview / perf / light / id overlays, FPS.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

	std::string_view in_game_screen::shadow_mode_label(shadow_mode mode)
	{
		switch (mode)
		{
		case shadow_mode::off:
			return lang::get("world.shadow.off");
		case shadow_mode::crisp:
			return lang::get("world.shadow.crisp");
		case shadow_mode::crisp_soft:
			return lang::get("world.shadow.crisp_soft");
		case shadow_mode::soft:
			return lang::get("world.shadow.soft");
		default:
			return lang::get("world.shadow.crisp");
		}
	}

	shadow_mode in_game_screen::next_shadow_mode(shadow_mode mode)
	{
		switch (mode)
		{
		case shadow_mode::off:
			return shadow_mode::crisp;
		case shadow_mode::crisp:
			return shadow_mode::crisp_soft;
		case shadow_mode::crisp_soft:
			return shadow_mode::soft;
		case shadow_mode::soft:
			return shadow_mode::off;
		default:
			return shadow_mode::crisp;
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void in_game_screen::draw_path_debug(renderer& target)
	{
		// the remaining planned steps (light green); the tile the player is sliding into shows darker below
		for (std::size_t i = m_path_index; i < m_path.size(); ++i)
		{
			const int sx = m_camera.origin_x() + m_path[i].x * tile_pixels;
			const int sy = m_camera.origin_y() + m_path[i].y * tile_pixels;
			target.fill_rect(rect{sx, sy, tile_pixels, tile_pixels}, path_planned_color);
		}
		// the tile currently being entered = the player's authoritative (destination) tile while moving
		if (m_player.is_moving())
		{
			const int sx = m_camera.origin_x() + m_player.tile_x() * tile_pixels;
			const int sy = m_camera.origin_y() + m_player.tile_y() * tile_pixels;
			target.fill_rect(rect{sx, sy, tile_pixels, tile_pixels}, path_entering_color);
		}
	}

	void in_game_screen::draw_tile_grid(renderer& target)
	{
		constexpr color grid_color = world_colors::debug_grid;
		constexpr color player_tile_color = world_colors::debug_player_tile;

		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		// share the camera's transform so the lattice scrolls with the ground during the slide
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();

		// A 1px line on every tile boundary, spanning the zoomed view.
		const int view_w = m_camera.view_width();
		const int view_h = m_camera.view_height();
		for (int x = ((origin_x % tile_pixels) + tile_pixels) % tile_pixels; x < view_w; x += tile_pixels)
		{
			target.fill_rect(rect{x, 0, 1, view_h}, grid_color);
		}
		for (int y = ((origin_y % tile_pixels) + tile_pixels) % tile_pixels; y < view_h; y += tile_pixels)
		{
			target.fill_rect(rect{0, y, view_w, 1}, grid_color);
		}

		// outline the player's own tile so character-on-tile alignment is unambiguous
		draw_tile_outline(target, player_x, player_y, player_tile_color, 0);
	}

	void in_game_screen::draw_tile_outline(renderer& target, int tile_x, int tile_y, const color& ink, int inset)
	{
		const int left = m_camera.origin_x() + tile_x * tile_pixels + inset;
		const int top = m_camera.origin_y() + tile_y * tile_pixels + inset;
		const int side = tile_pixels - 2 * inset;
		if (side <= 0)
		{
			return;
		}
		target.fill_rect(rect{left, top, side, 1}, ink);
		target.fill_rect(rect{left, top + side - 1, side, 1}, ink);
		target.fill_rect(rect{left, top, 1, side}, ink);
		target.fill_rect(rect{left + side - 1, top, 1, side}, ink);
	}

	void in_game_screen::draw_tile_tints(renderer& target)
	{
		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		const int radius_squared = m_render_radius_tiles * m_render_radius_tiles;

		// gameobject tiles this frame (a tile is "object" if any streamed object stands on it)
		std::unordered_set<std::uint32_t> object_tiles;
		object_tiles.reserve(m_map_objects.size());
		for (const auto& entry : m_map_objects)
		{
			object_tiles.insert(pack_tile(entry.second.tile_x, entry.second.tile_y));
		}

		// One fill per tile: teleport (blue) > object (green) > blocked (red); out-of-bounds tiles skipped.
		for (int tile_y = player_y - m_render_radius_tiles; tile_y <= player_y + m_render_radius_tiles; ++tile_y)
		{
			for (int tile_x = player_x - m_render_radius_tiles; tile_x <= player_x + m_render_radius_tiles; ++tile_x)
			{
				const int offset_x = tile_x - player_x;
				const int offset_y = tile_y - player_y;
				if (offset_x * offset_x + offset_y * offset_y > radius_squared)
					continue;
				if (!m_map.in_bounds(tile_x, tile_y))
					continue;

				const std::uint32_t key = pack_tile(tile_x, tile_y);
				// HB-0757: the server-owned flags lay their own tints over the base chain below
				const rect tile_rect{origin_x + tile_x * tile_pixels, origin_y + tile_y * tile_pixels, tile_pixels,
				                     tile_pixels};
				if (game::has_tile_flag(m_map, tile_x, tile_y, game::tile_flag::no_damage))
				{
					target.fill_rect(tile_rect, world_colors::debug_tint_no_damage);
				}
				if (game::has_tile_flag(m_map, tile_x, tile_y, game::tile_flag::farm))
				{
					target.fill_rect(tile_rect, world_colors::debug_tint_farm);
				}
				std::optional<color> tint;
				if (m_teleport_tiles.contains(key))
					tint = tint_teleport_color;
				else if (object_tiles.contains(key))
					tint = tint_object_color;
				else if (!m_map.is_passable(tile_x, tile_y))
					tint = tint_blocked_color;
				if (!tint.has_value())
					continue;

				target.fill_rect(rect{origin_x + tile_x * tile_pixels, origin_y + tile_y * tile_pixels,
				                      tile_pixels, tile_pixels},
				                 *tint);
			}
		}

#ifdef DEF_CLAUDE_TESTING
		draw_teleport_override_marks(target); // HB-0753: added / removed / picked teleport pads
#endif

		// creature spawn regions (server-streamed): tint each home anchor tile and outline its spawn rectangle
		// so spawn placement + roam area can be checked against the terrain. Drawn last so they sit on top.
		for (const spawn_region& spawn : m_creature_spawns)
		{
			target.fill_rect(rect{origin_x + spawn.anchor_x * tile_pixels, origin_y + spawn.anchor_y * tile_pixels,
			                      tile_pixels, tile_pixels},
			                 tint_spawn_anchor_color);

			const int left = origin_x + spawn.rect_x * tile_pixels;
			const int top = origin_y + spawn.rect_y * tile_pixels;
			const int width = spawn.rect_w * tile_pixels;
			const int height = spawn.rect_h * tile_pixels;
			target.fill_rect(rect{left, top, width, 1}, spawn_outline_color);
			target.fill_rect(rect{left, top + height - 1, width, 1}, spawn_outline_color);
			target.fill_rect(rect{left, top, 1, height}, spawn_outline_color);
			target.fill_rect(rect{left + width - 1, top, 1, height}, spawn_outline_color);
		}
	}

	std::size_t in_game_screen::draw_map_overview(renderer& target)
	{
		const int map_pixels_w = m_map.width * tile_pixels;
		const int map_pixels_h = m_map.height * tile_pixels;
		if (map_pixels_w <= 0 || map_pixels_h <= 0)
		{
			return 0;
		}

		// scale the whole map to fit the view (the whole WINDOW), centered
		const int overview_w = target.ui_width();
		const float scale = std::min(static_cast<float>(overview_w) / static_cast<float>(map_pixels_w),
		                             static_cast<float>(native_height) / static_cast<float>(map_pixels_h));
		// with the render scale applied, a logical coord L lands at device L*scale; choose a logical
		// origin so the scaled map is centered in the view
		const float origin_x = (static_cast<float>(overview_w) - map_pixels_w * scale) / 2.0f / scale;
		const float origin_y = (static_cast<float>(native_height) - map_pixels_h * scale) / 2.0f / scale;
		const int base_x = static_cast<int>(origin_x);
		const int base_y = static_cast<int>(origin_y);

		target.set_render_scale(scale, scale);
		std::size_t drawn = 0;
		for (int tile_y = 0; tile_y < m_map.height; ++tile_y)
		{
			for (int tile_x = 0; tile_x < m_map.width; ++tile_x)
			{
				const std::uint16_t id = m_map.tile_id[m_map.index(tile_x, tile_y)];
				if (id == hb::shared::game::tile_id_none)
				{
					continue;
				}
				m_tiles.draw(target, id, base_x + tile_x * tile_pixels, base_y + tile_y * tile_pixels);
				++drawn;
			}
		}
		target.set_render_scale(1.0f, 1.0f);

		// a marker at the player's place on the overview (drawn at native scale)
		constexpr color marker_color = world_colors::debug_light_marker;
		constexpr int marker_half = 2;
		const int marker_x =
			static_cast<int>((origin_x + (static_cast<float>(m_player.tile_x()) + 0.5f) * tile_pixels) * scale);
		const int marker_y =
			static_cast<int>((origin_y + (static_cast<float>(m_player.tile_y()) + 0.5f) * tile_pixels) * scale);
		target.fill_rect(rect{marker_x - marker_half, marker_y - marker_half, marker_half * 2 + 1, marker_half * 2 + 1},
		                 marker_color);

		// The sun marker, clamped to the overview's edge when it sits outside the map.
		constexpr color sun_color = world_colors::debug_sun;
		constexpr color sun_core_color = world_colors::debug_sun_core;
		constexpr int sun_half = 4;
		constexpr int sun_core_half = 1;
		const int sun_true_x = static_cast<int>((origin_x + m_light.world_x_pixels()) * scale);
		const int sun_true_y = static_cast<int>((origin_y + m_light.world_y_pixels()) * scale);
		const int overview_left = static_cast<int>(origin_x * scale);
		const int overview_top = static_cast<int>(origin_y * scale);
		const int overview_right = static_cast<int>((origin_x + map_pixels_w) * scale);
		const int overview_bottom = static_cast<int>((origin_y + map_pixels_h) * scale);
		const int sun_x = std::clamp(sun_true_x, overview_left, overview_right - 1);
		const int sun_y = std::clamp(sun_true_y, overview_top, overview_bottom - 1);
		target.fill_rect(rect{sun_x - sun_half, sun_y - sun_half, sun_half * 2 + 1, sun_half * 2 + 1}, sun_color);
		target.fill_rect(rect{sun_x - sun_core_half, sun_y - sun_core_half, sun_core_half * 2 + 1,
		                      sun_core_half * 2 + 1},
		                 sun_core_color);
		return drawn;
	}

	void in_game_screen::draw_perf_overlay(renderer& target)
	{
		// one size throughout (user, 2026-10-20); only the headings and the FPS figure are bold
		// HB-0711: a named smaller size (the panel covered most of the window); at() is the per-frame path
		const float panel_height = m_context.font_regular.get_pixel_height() * perf_panel::font_size_factor;
		const perf_fonts fonts{m_context.fonts.at(font_face::general, panel_height),
		                       m_context.fonts.at(font_face::general_bold, panel_height),
		                       m_context.fonts.at(font_face::general_bold, panel_height)};
		m_perf_panel.observe_frame(target.last_draw_stats());
		if (m_perf_panel.refresh_due())
		{
			perf_sample sample;
			sample.tiles = m_last_tiles_drawn;
			sample.entities = m_remote_entities.size();
			sample.effects = m_effects.world_sprite_count() + m_spells.world_sprite_count();
			sample.lights = m_last_lit_effects;
			sample.emitters = m_lights.count();
			sample.ping_ms = m_context.session.server_ping_ms;
			sample.bytes_sent_total = m_connection.bytes_sent();
			sample.bytes_received_total = m_connection.bytes_received();
			target.get_output_size(sample.output_width, sample.output_height);
			sample.view_width = m_camera.view_width();
			sample.view_height = m_camera.view_height();
			sample.zoom = m_camera_zoom;
			// HB-0398: the last click-to-move request, so the Debug tab's pathfinder rows can be compared by hand
			if (!m_path_history.empty())
			{
				const path_request_record& last = m_path_history.back();
				sample.has_path = true;
				sample.path_ms = last.stats.milliseconds;
				sample.path_nodes = last.stats.expanded_nodes;
			}
			m_perf_panel.refresh(target, fonts, sample);
		}
		m_perf_panel.draw(target, fonts);
	}

	void in_game_screen::draw_light_overlay_world(renderer& target)
	{
		constexpr color bearing_color = world_colors::debug_lamp_bearing;
		constexpr color shadow_ray_color = world_colors::debug_shadow_ray;
		constexpr int ray_dot = 2;                             // dot size (and the dotted ray's on/off unit)
		constexpr int bearing_reach = 480;                     // how far the bearing ray extends, in view px
		constexpr int shadow_reference_height = 56;            // a body-height pole, so the ray length IS the cast
		constexpr int sun_half = 5;
		constexpr int sun_arm_half = 1; // the cross's arms are three pixels thick

		const double player_wx = m_player.tile_x() * tile_pixels + tile_pixels / 2.0;
		const double player_wy = m_player.tile_y() * tile_pixels + tile_pixels / 2.0;
		const double light_wx = m_light.world_x_pixels();
		const double light_wy = m_light.world_y_pixels();
		const int px = m_camera.to_screen_x(player_wx);
		const int py = m_camera.to_screen_y(player_wy);

		const double toward_x = light_wx - player_wx;
		const double toward_y = light_wy - player_wy;
		const double distance = std::hypot(toward_x, toward_y);
		if (distance > 0.0)
		{
			// dotted bearing ray (every other dot) toward the lamp, clipped to its true distance
			const double unit_x = toward_x / distance;
			const double unit_y = toward_y / distance;
			const int reach = static_cast<int>(std::min<double>(distance, bearing_reach));
			for (int step = 0; step < reach; step += ray_dot * 2)
			{
				target.fill_rect(rect{px + static_cast<int>(std::lround(unit_x * step)),
				                      py + static_cast<int>(std::lround(unit_y * step)), ray_dot, ray_dot},
				                 bearing_color);
			}
		}

		// The player's own shadow ray: the live projection applied to a body-height pole.
		const shadow_projection projection = combined_projection_at(player_wx, player_wy);
		const double tip_dx = static_cast<double>(projection.x_per_height) * shadow_reference_height;
		const double tip_dy = static_cast<double>(projection.y_per_height) * shadow_reference_height;
		const double tip_distance = std::hypot(tip_dx, tip_dy);
		const int tip_steps = static_cast<int>(tip_distance / ray_dot);
		for (int step = 0; step <= tip_steps; ++step)
		{
			const double along = tip_steps > 0 ? static_cast<double>(step) / tip_steps : 0.0;
			target.fill_rect(rect{px + static_cast<int>(std::lround(tip_dx * along)),
			                      py + static_cast<int>(std::lround(tip_dy * along)), ray_dot, ray_dot},
			                 color{shadow_ray_color.r, shadow_ray_color.g, shadow_ray_color.b,
			                       static_cast<std::uint8_t>(shadow_ray_color.a * projection.strength)});
		}

		// the lamp's ground marker, when its ground position is actually inside the view
		const int sun_x = m_camera.to_screen_x(light_wx);
		const int sun_y = m_camera.to_screen_y(light_wy);
		if (sun_x >= -sun_half && sun_x < m_camera.view_width() + sun_half && sun_y >= -sun_half &&
		    sun_y < m_camera.view_height() + sun_half)
		{
			target.fill_rect(rect{sun_x - sun_half, sun_y - sun_arm_half, sun_half * 2 + 1, sun_arm_half * 2 + 1},
			                 bearing_color);
			target.fill_rect(rect{sun_x - sun_arm_half, sun_y - sun_half, sun_arm_half * 2 + 1, sun_half * 2 + 1},
			                 bearing_color);
		}
	}

	void in_game_screen::draw_light_overlay_readout(renderer& target)
	{
		font& body = m_context.font_regular;
		constexpr color text_color = world_colors::debug_light_text;
		constexpr color shadow_color = world_colors::debug_light_text_shadow;
		// The block's rows below the elevation line, by readout slot.
		constexpr int sky_line = 2;
		constexpr int legacy_line = 3;
		constexpr int at_player_line = 4;

		const double player_wx = m_player.tile_x() * tile_pixels + tile_pixels / 2.0;
		const double player_wy = m_player.tile_y() * tile_pixels + tile_pixels / 2.0;
		const double toward_x = m_light.world_x_pixels() - player_wx;
		const double toward_y = m_light.world_y_pixels() - player_wy;
		// screen-compass bearing toward the lamp: 0 = up/north, clockwise positive
		const double bearing =
			std::fmod(std::atan2(toward_x, -toward_y) * degrees_per_radian + full_circle_degrees, full_circle_degrees);
		const double wobble_pct =
			m_light.base_altitude_pixels() > 0.0
				? (m_light.effective_altitude_pixels() / m_light.base_altitude_pixels() - 1.0) * percent_scale
				: 0.0;
		const shadow_projection projection = combined_projection_at(player_wx, player_wy);
		const double stretch = std::hypot(projection.x_per_height, projection.y_per_height);

		// The cycle phase from the light model's own time, not the relayed server clock.
		constexpr double morning_until = 0.4;
		constexpr double midday_until = 0.6;
		const double time = m_light.time_of_day();
		const double day_strength = m_light.time_strength();
		std::string_view phase = "midday";
		if (day_strength <= 0.0)
			phase = "night";
		else if (day_strength < 1.0)
			phase = time < clock_half_cycle ? "dawn" : "dusk";
		else if (time < morning_until)
			phase = "morning";
		else if (time > midday_until)
			phase = "evening";
		body.draw_text_shadowed(target,
		                        std::format("time {:.2f} ({})  sun map ({:.2f}, {:.2f})  height {:.2f} ({:+.1f}% wobble)",
		                                    time, phase, m_light.normalized_x(), m_light.normalized_y(),
		                                    m_light.normalized_altitude(), wobble_pct),
		                        readout_x, light_readout_y, text_color, shadow_color);
		// the sun's elevation ABOVE THE HORIZON as seen from the player - the intuitive "how high is the
		// sun" number (90 = overhead, 0 = on the horizon); shadow stretch is exactly cot(elevation)
		const double elevation =
			std::atan2(m_light.effective_altitude_pixels(), std::hypot(toward_x, toward_y)) * degrees_per_radian;
		body.draw_text_shadowed(
			target,
			std::format("elev {:.0f} deg  bearing {:.0f} deg  dist {:.0f}t  shadow x{:.2f}  strength {:.0f}%",
		                elevation, bearing, std::hypot(toward_x, toward_y) / tile_pixels, stretch,
		                projection.strength * static_cast<float>(percent_scale)),
			readout_x, light_readout_y + readout_line_height, text_color, shadow_color);

		// The celestial field, new sum against legacy colour, from one instant: expect a delta of 0 at noon and
		// midnight, at most 1 at dawn and dusk; 2 or more is a mapping bug.
		const double sky_keep = 1.0 - m_weather.ambient_gloom();
		const color sun_fill = m_light.sun_fill_color(sky_keep);
		const color moon_fill = m_light.moon_fill_color(sky_keep);
		const color legacy = m_light.legacy_ambient_color(sky_keep);
		const int field_r = sun_fill.r + moon_fill.r;
		const int field_g = sun_fill.g + moon_fill.g;
		const int field_b = sun_fill.b + moon_fill.b;
		const int delta = std::max({std::abs(field_r - legacy.r), std::abs(field_g - legacy.g),
		                            std::abs(field_b - legacy.b)});
		body.draw_text_shadowed(target,
		                        std::format("sun {},{},{}  moon {},{},{}  sky keep {:.2f}",
		                                    static_cast<int>(sun_fill.r), static_cast<int>(sun_fill.g),
		                                    static_cast<int>(sun_fill.b), static_cast<int>(moon_fill.r),
		                                    static_cast<int>(moon_fill.g), static_cast<int>(moon_fill.b),
		                                    sky_keep),
		                        readout_x, light_readout_y + readout_line_height * sky_line, text_color, shadow_color);
		// The light actually reaching the player: the field sampled at their feet, lamps included.
		const world_point lit_at = entity_render_center(m_player, 0.0, tile_pixels);
		const color at_player = m_light_field.empty() ? unlit_color
		                                              : m_light_field.sample(lit_at.x, lit_at.y);
		body.draw_text_shadowed(
			target,
			std::format("light at player {},{},{}  (sky alone {},{},{})", static_cast<int>(at_player.r),
			            static_cast<int>(at_player.g), static_cast<int>(at_player.b), field_r, field_g, field_b),
			readout_x, light_readout_y + readout_line_height * at_player_line, text_color, shadow_color);
		body.draw_text_shadowed(target,
		                        std::format("sky {},{},{}  legacy {},{},{}  delta {}  drawn: {}", field_r,
		                                    field_g, field_b, static_cast<int>(legacy.r),
		                                    static_cast<int>(legacy.g), static_cast<int>(legacy.b), delta,
		                                    m_context.game.debug_legacy_ambient ? "legacy" : "field"),
		                        readout_x, light_readout_y + readout_line_height * legacy_line, text_color,
		                        shadow_color);
	}

	void in_game_screen::draw_object_id_labels(renderer& target)
	{
		const float zoom = m_camera_zoom;
		const float overlay_scale = this->overlay_scale();
		font& label_font = m_context.font_label;
		const int line_height = label_font.get_line_height();
		// world px -> the crisp UI layer, the same mapping the nameplates use
		const auto to_ui_x = [&](double world_x)
		{
			return static_cast<float>(m_camera.to_screen_x(world_x)) / zoom * overlay_scale;
		};
		const auto to_ui_y = [&](double world_y)
		{
			return static_cast<float>(m_camera.to_screen_y(world_y)) / zoom;
		};
		// a dark plate under a bright value, clipped away when fully off-view
		const auto draw_plated_text = [&](std::string_view text, float x, float y)
		{
			const int text_width = label_font.measure_text(text);
			const rect plate{static_cast<int>(std::lround(x)) - object_id_label_padding,
			                 static_cast<int>(std::lround(y)) - object_id_label_padding,
			                 text_width + object_id_label_padding * 2,
			                 line_height + object_id_label_padding * 2};
			if (plate.x + plate.width < 0 || plate.y + plate.height < 0 || plate.x > target.ui_width()
			    || plate.y > ui_view_height)
			{
				return;
			}
			target.fill_rect(plate, object_id_plate_color);
			label_font.draw_text_scaled(target, text, x, y, 1.0f, object_id_text_color);
		};

		// each streamed object's display id, hugging the bottom-right corner of its art bounds
		if (m_context.game.debug_object_ids)
		{
			for (const auto& [object_id, object] : m_map_objects)
			{
				const object_art_ref art_ref = object_art_of(object.display_id, object.is_stump());
				const hb::shared::sprite_sheet::sprite_frame frame = art_ref.art->get_frame(art_ref.frame);
				const double art_left = object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x;
				const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
				const std::string text = std::to_string(object.display_id);
				const float x = to_ui_x(art_left + frame.width)
				    - static_cast<float>(label_font.measure_text(text) + object_id_label_padding);
				const float y =
					to_ui_y(art_top + frame.height) - static_cast<float>(line_height + object_id_label_padding);
				draw_plated_text(text, x, y);
			}
		}

		// The middle-click target: outline its bounds and probe the cursor's art-local pixel inside them.
		if (m_debug_target_object == 0)
		{
			return;
		}
		const auto found = m_map_objects.find(m_debug_target_object);
		if (found == m_map_objects.end())
		{
			if (!m_dev_withheld_objects.contains(m_debug_target_object))
			{
				m_debug_target_object = 0; // the target streamed out (a removed one is still picked: HB-0802)
			}
			return;
		}
		const auto& object = found->second;
		const object_art_ref art_ref = object_art_of(object.display_id, object.is_stump());
		const hb::shared::sprite_sheet::sprite_frame frame = art_ref.art->get_frame(art_ref.frame);
		const double art_left = object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x;
		const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
		const int left = static_cast<int>(std::lround(to_ui_x(art_left)));
		const int top = static_cast<int>(std::lround(to_ui_y(art_top)));
		const int right = static_cast<int>(std::lround(to_ui_x(art_left + frame.width)));
		const int bottom = static_cast<int>(std::lround(to_ui_y(art_top + frame.height)));
		target.fill_rect(rect{left, top, right - left, 1}, object_target_outline_color);
		target.fill_rect(rect{left, bottom - 1, right - left, 1}, object_target_outline_color);
		target.fill_rect(rect{left, top, 1, bottom - top}, object_target_outline_color);
		target.fill_rect(rect{right - 1, top, 1, bottom - top}, object_target_outline_color);

		if (!m_context.game.debug_object_ids)
		{
			return; // the art-local probe belongs to the object-ids overlay
		}

		// the cursor -> world mapping the click-to-move picker uses, then into the frame's own pixels
		int world_ui_x = m_context.mouse_x;
		int world_ui_y = m_context.mouse_y;
		m_context.target.map_ui_to_world(world_ui_x, world_ui_y, world_ui_x, world_ui_y);
		double world_x = m_camera.to_world_x(static_cast<int>(std::lround(world_ui_x * zoom)));
		double world_y = m_camera.to_world_y(static_cast<int>(std::lround(world_ui_y * zoom)));
		const float probe_anchor_x = static_cast<float>(m_context.mouse_x);
		const float probe_anchor_y = static_cast<float>(m_context.mouse_y);
		const int art_x = static_cast<int>(std::floor(world_x - art_left));
		const int art_y = static_cast<int>(std::floor(world_y - art_top));
		if (art_x < 0 || art_x >= frame.width || art_y < 0 || art_y >= frame.height)
		{
			return; // the readout only exists while the cursor is inside the object
		}
		// clear the cursor sprite's own footprint (it draws over everything in a final overlay pass, so
		// a label at the tip would hide behind it): drop below its scaled bottom edge
		const auto cursor_piece =
			m_context.ui_widgets[ui_widgets::cursor].get_frame(static_cast<std::size_t>(cursor_frame()));
		const float cursor_clearance = static_cast<float>(cursor_piece.logical_height())
		    * effective_cursor_scale(m_context.graphics.cursor_scale)
		    + static_cast<float>(object_probe_gap_y);
		draw_plated_text(std::format("{}, {}", art_x, art_y),
		                 probe_anchor_x + static_cast<float>(object_probe_gap_x),
		                 probe_anchor_y + cursor_clearance);
	}

#endif

	void in_game_screen::update_fps_counter(double frame_seconds)
	{
		if (frame_seconds <= 0.0)
		{
			return;
		}
		constexpr std::size_t fps_window_cap = 2048; // ~14s at 144 fps
		constexpr double fps_refresh_seconds = 1.0;
		m_fps_window.push_back(frame_seconds);
		while (m_fps_window.size() > fps_window_cap)
		{
			m_fps_window.pop_front();
		}
		m_fps_accum_seconds += frame_seconds;
		++m_fps_accum_frames;
		if (m_fps_accum_seconds < fps_refresh_seconds)
		{
			return;
		}
		m_fps_current = static_cast<double>(m_fps_accum_frames) / m_fps_accum_seconds;
		double total = 0.0;
		for (const double seconds : m_fps_window)
		{
			total += seconds;
		}
		m_fps_average = total > 0.0 ? static_cast<double>(m_fps_window.size()) / total : 0.0;
		// 1% low = the mean framerate over the slowest 1% of recent frames
		std::vector<double> sorted(m_fps_window.begin(), m_fps_window.end());
		std::sort(sorted.begin(), sorted.end());
		const std::size_t worst = std::max<std::size_t>(1, sorted.size() / percent_full);
		double low_total = 0.0;
		for (std::size_t i = sorted.size() - worst; i < sorted.size(); ++i)
		{
			low_total += sorted[i];
		}
		m_fps_low = low_total > 0.0 ? static_cast<double>(worst) / low_total : 0.0;
		m_fps_accum_seconds = 0.0;
		m_fps_accum_frames = 0;
	}

	void in_game_screen::draw_fps_counter(renderer& target)
	{
		const fps_display mode = m_context.game.fps_readout;
		if (mode == fps_display::none)
		{
			return;
		}
		constexpr int fps_x = 8; // the top-left corner, above the dev readouts
		constexpr int fps_y = 8;
		std::string line;
		const auto append = [&line](const std::string& part) {
			if (!line.empty())
			{
				line += "  ";
			}
			line += part;
		};
		if (fps_shows_current(mode))
		{
			append(lang::format("world.fps_current", {std::format("{:.0f}", m_fps_current)}));
		}
		if (fps_shows_average(mode))
		{
			append(lang::format("world.fps_average", {std::format("{:.0f}", m_fps_average)}));
		}
		if (fps_shows_one_percent(mode))
		{
			append(lang::format("world.fps_low", {std::format("{:.0f}", m_fps_low)}));
		}
		if (!line.empty())
		{
			m_context.font_regular.draw_text_shadowed(target, line, fps_x, fps_y, ui_colors::fps_readout_ink,
			                                          ui_colors::fps_readout_shadow);
		}
	}
} // namespace hb::client
