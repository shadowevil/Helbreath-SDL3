#include "in_game_screen.h"
#include "ui_colors.h"

#include "angles.h"
#include "content_cache.h" // item_of (the worn glow lights)
#include "entity_renderer.h"
#include "fireflies.h"
#include "graphics_settings.h"
#include "light_emitters.h" // object-mounted lights (lamp posts, wall torches) from light_emitters.json
#include "renderer.h"
#include "sprite.h"

#include "shared/game/map_file.h" // map_flags (the wall search)
#include "shared/game/tile_geometry.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>
#include <utility>
#include <vector>

// The in-game screen's lighting: emitter math, light gathering, shadows, channel lights and the depth stamp.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

	double in_game_screen::beam_plateau_for_rung(int rung)
	{
		constexpr int last_rung = beam_ladder_steps - 1;
		return beam_plateau_max * rung / last_rung;
	}

	int in_game_screen::beam_rung_for(const light_emitter& emitter)
	{
		const double strength = std::clamp(static_cast<double>(light_controller::pool_strength(emitter)), 0.0, 1.0);
		return static_cast<int>(std::lround(strength * (beam_ladder_steps - 1)));
	}

	float in_game_screen::pool_intensity(const light_emitter& emitter)
	{
		const float lit = light_controller::pool_strength(emitter) * emitter.flicker_scale;
		return emitter.visible_source ? static_cast<float>(lit * lit_source_pool_share) : lit;
	}

	float in_game_screen::pool_reach_scale(const light_emitter& emitter)
	{
		return std::sqrt(std::max(0.0f, emitter.flicker_scale));
	}

	color in_game_screen::scaled_tint(const color& tint, float intensity)
	{
		const auto channel = [intensity](std::uint8_t value)
		{
			return static_cast<std::uint8_t>(
				std::clamp<std::int32_t>(std::lround(value * intensity), 0, channel_max));
		};
		return color{channel(tint.r), channel(tint.g), channel(tint.b), tint.a};
	}

	std::pair<color, int> in_game_screen::overdriven(const color& tint, double scale)
	{
		if (scale <= 0.0)
		{
			return {unlit_color, 0};
		}
		const int passes = std::max(1, static_cast<int>(std::ceil(scale)));
		return {scaled_tint(tint, static_cast<float>(scale / passes)), passes};
	}

	in_game_screen::ground_light in_game_screen::ground_light_for(const light_emitter& emitter)
	{
		ground_light light;
		const float ground = pool_intensity(emitter);
		light.has_beam = emitter.hard_edged;
		if (!light.has_beam)
		{
			// an artificial wash is ONE soft tier and spends all of its light there: it models the player's
			// attention rather than a fixture, and a thing with no cone casts no cone's footprint
			std::tie(light.field_lit, light.field_passes) = overdriven(emitter.tint, ground);
			return light;
		}
		std::tie(light.field_lit, light.field_passes) = overdriven(emitter.tint, ground * pool_field_share);
		std::tie(light.beam_lit, light.beam_passes) = overdriven(emitter.tint, ground * pool_beam_share);
		light.beam_rung = beam_rung_for(emitter);
		return light;
	}

	double in_game_screen::strike_height_of(std::span<const world_point> channel)
	{
		return channel.size() >= 2 ? channel.back().y - channel.front().y : 0.0;
	}

	double in_game_screen::flame_noise(double t)
	{
		return flame_wave_a_weight * std::sin(t)
		       + flame_wave_b_weight * std::sin(t * flame_wave_b_rate + flame_wave_b_phase)
		       + flame_wave_c_weight * std::sin(t * flame_wave_c_rate + flame_wave_c_phase);
	}

	double in_game_screen::depth_row_biased(double row, int view_tile_y)
	{
		return std::clamp(row - view_tile_y + depth_tile_bias, 0.0, static_cast<double>(depth_channel_max));
	}

	float in_game_screen::depth_row_of(const light_emitter& emitter, int view_tile_y)
	{
		const double row = emitter.depth_row_override.value_or(emitter.world_y / tile_pixels);
		return static_cast<float>(depth_row_biased(row, view_tile_y));
	}

	float in_game_screen::source_depth_row_of(const light_emitter& emitter, int view_tile_y)
	{
		if (emitter.source_depth_row)
		{
			return static_cast<float>(depth_row_biased(*emitter.source_depth_row, view_tile_y));
		}
		return depth_row_of(emitter, view_tile_y);
	}

	color in_game_screen::depth_tint_for(double row, int view_tile_y)
	{
		// through depth_row_biased, not a second copy of the same expression - see the note there on why the
		// writer and the reader of this buffer must not each own their own bias and clamp
		const double biased = depth_row_biased(row, view_tile_y);
		const double whole = std::floor(biased);
		const auto fraction = static_cast<std::uint8_t>(
			std::clamp<std::int32_t>(std::lround((biased - whole) * depth_channel_max), 0, depth_channel_max));
		return color{static_cast<std::uint8_t>(whole), fraction, 0, opaque_alpha};
	}

	in_game_screen::pool_shape in_game_screen::pool_shape_at(const light_emitter& emitter, double x, double y)
	{
		pool_shape shape;
		const double dx = (x - emitter.world_x) / emitter.radius;
		const double dy = (y - emitter.world_y) / emitter.radius_y;
		const double field_distance = std::hypot(dx, dy); // 1 on the pool's ellipse, whatever its aspect
		if (field_distance >= 1.0)
		{
			return shape;
		}
		shape.tiers = pool_field_share * glow_falloff(field_distance, 0.0, pool_field_power);
		shape.centre = pool_field_share;
		// The drawn tier's own curve on both draw paths, so the shape matches the light the screen shows.
		if (emitter.hard_edged)
		{
			shape.tiers += pool_beam_share * glow_falloff(field_distance / pool_beam_fraction,
			                                              beam_plateau_for_rung(beam_rung_for(emitter)),
			                                              pool_beam_power);
			shape.centre += pool_beam_share;
		}
		// The fitting's aim: the same angular test make_cone_glow bakes, evaluated in ground space.
		if (emitter.cone_degrees < full_circle_degrees)
		{
			const double half_angle =
				std::clamp(static_cast<double>(emitter.cone_degrees), 1.0, full_circle_degrees) * 0.5
				* radians_per_degree;
			const double solid_angle =
				half_angle * (1.0 - std::clamp(static_cast<double>(emitter.cone_softness), 0.0, 1.0));
			const double facing = emitter.cone_facing_degrees * radians_per_degree;
			// remainder folds the bearing difference into [-pi, pi], so the fabs below is a true off-axis
			// angle and a cone aimed near 0/360 does not read as pointing the other way
			const double off_axis =
				std::abs(std::remainder(std::atan2(dy, dx) - facing, two_pi));
			if (off_axis >= half_angle)
			{
				return pool_shape{}; // outside the cone: this light does not reach the point at all
			}
			if (off_axis > solid_angle)
			{
				shape.cone = 1.0 - smoothstep01((off_axis - solid_angle)
				                                / std::max(min_cone_edge_radians, half_angle - solid_angle));
				shape.coned = true;
			}
		}
		return shape;
	}

	double in_game_screen::local_shadow_claim(const light_emitter& emitter, double caster_x, double caster_y)
	{
		const pool_shape shape = pool_shape_at(emitter, caster_x, caster_y);
		if (shape.centre <= 0.0)
		{
			return 0.0;
		}
		double claim = light_controller::pool_strength(emitter) * lamp_shadow_authority * shape.tiers / shape.centre;
		if (shape.coned)
		{
			claim *= shape.cone;
		}
		return claim;
	}

	std::array<entity_renderer::body_light, max_model_lights> in_game_screen::body_lights_at(double world_x,
	                                                                                        double world_y) const
	{
		using body_light = entity_renderer::body_light;
		std::array<body_light, max_model_lights> strongest{};
		std::array<double, max_model_lights> strengths{}; // the brightest channel of each kept light
		// what lights everything alike (sun, moon, the weather's floor), per channel, as the light layer adds it
		std::array<double, colour_channels> ambient{};
		std::array<double, colour_channels> pointed{}; // every kept light's level, summed
		const auto level_of = [](std::uint8_t channel, double scale)
		{
			return static_cast<double>(channel) / channel_max_double * scale;
		};
		for (const light_emitter& emitter : m_lights.emitters())
		{
			if (emitter.shape == light_shape::fill)
			{
				const double scale = pool_intensity(emitter);
				ambient[0] += level_of(emitter.tint.r, scale);
				ambient[1] += level_of(emitter.tint.g, scale);
				ambient[2] += level_of(emitter.tint.b, scale);
				continue;
			}
			// a channel has no one place to shine from; a light that only lifts what it covers has no side
			if (emitter.shape != light_shape::radial || !emitter.directional || emitter.radius <= 0.0
			    || emitter.radius_y <= 0.0)
			{
				continue;
			}
			const pool_shape shape = pool_shape_at(emitter, world_x, world_y);
			if (shape.centre <= 0.0)
			{
				continue;
			}
			// the pool's depth compare, as light_depth.hlsl cuts it off a sprite: a body standing in front of the
			// light's row does not receive it (the sprite beside it would stay dark), ramping over the same softness
			double received = 1.0;
			if (emitter.occludable && m_context.game.debug_depth_lit)
			{
				const double light_row = emitter.depth_row_override.value_or(emitter.world_y / tile_pixels);
				const double ahead = world_y / tile_pixels - light_row;
				received = 1.0 - std::clamp(ahead / static_cast<double>(pool_depth_softness), 0.0, 1.0);
				if (received <= 0.0)
				{
					continue;
				}
			}
			// the level the pool lays here: a lamp's two tiers each at their share, a soft light's one tier whole
			const double reach =
				(emitter.hard_edged ? shape.tiers : shape.tiers / shape.centre) * shape.cone * received;
			const double scale = pool_intensity(emitter) * reach;
			const std::array<double, colour_channels> level{level_of(emitter.tint.r, scale),
			                                                 level_of(emitter.tint.g, scale),
			                                                 level_of(emitter.tint.b, scale)};
			const double peak = std::max({level[0], level[1], level[2]});
			// keep the strongest few, weakest out first
			const auto weakest = std::ranges::min_element(strengths);
			if (peak <= *weakest)
			{
				continue;
			}
			const auto slot = static_cast<std::size_t>(weakest - strengths.begin());
			strengths[slot] = peak;
			body_light& kept = strongest[slot];
			kept.offset_x = static_cast<float>(emitter.world_x + emitter.source_offset_x - world_x);
			kept.offset_y = static_cast<float>(emitter.world_y - world_y);
			kept.height = static_cast<float>(emitter.height);
			for (std::size_t channel = 0; channel < colour_channels; ++channel)
			{
				kept.share[channel] = static_cast<float>(level[channel]);
			}
		}
		for (const body_light& kept : strongest)
		{
			for (std::size_t channel = 0; channel < colour_channels; ++channel)
			{
				pointed[channel] += kept.share[channel];
			}
		}
		// each light's share of what the light layer shows here: it saturates at white, so past it the lights' part
		// is only what the ambient leaves room for
		for (std::size_t channel = 0; channel < colour_channels; ++channel)
		{
			const double floor = std::min(ambient[channel], 1.0);
			const double shown = std::min(floor + pointed[channel], 1.0);
			const double room = shown - floor;
			const double scale = pointed[channel] > 0.0 && shown > 0.0 ? room / pointed[channel] / shown : 0.0;
			for (body_light& kept : strongest)
			{
				kept.share[channel] = static_cast<float>(kept.share[channel] * scale);
			}
		}
		return strongest;
	}

	shadow_projection in_game_screen::combined_projection_at(double world_x, double world_y) const
	{
		// The dominant light at the caster wins its shadow (lighting-rework.md 6); one shadow per caster.
		// The player's focus light declares produces_shadows = false, so it never claims one.
		return shadow_claim_at(world_x, world_y).projection;
	}

	in_game_screen::shadow_claim in_game_screen::shadow_claim_at(double world_x, double world_y) const
	{
		shadow_claim winner;
		winner.projection = m_light.projection_at(world_x, world_y);
		auto best_claim = static_cast<double>(winner.projection.strength);
		const std::span<const light_emitter> emitters = m_lights.emitters();
		for (std::size_t index = 0; index < emitters.size(); ++index)
		{
			const light_emitter& emitter = emitters[index];
			// fills have no position to cast from, and a light at ground level has no height to cast by
			if (!emitter.produces_shadows || emitter.shape != light_shape::radial || emitter.height <= 0.0
			    || emitter.radius <= 0.0 || emitter.radius_y <= 0.0)
			{
				continue;
			}
			const double claim = local_shadow_claim(emitter, world_x, world_y);
			if (claim <= best_claim)
			{
				continue;
			}
			// project_from is the shared rule, so a lamp's shadow follows the same geometry as the sun's; it casts
			// from the flame's column, not the pool's
			winner.projection = light_source::project_from(emitter.world_x + emitter.source_offset_x, emitter.world_y,
			                                              emitter.height, claim, world_x, world_y);
			winner.source = static_cast<int>(index);
			best_claim = claim;
		}
		return winner;
	}

	// The point a renderable casts its shadow from, derived in one place; false for items and rain.
	bool in_game_screen::caster_world_point(const draw_item& item, double extra_seconds, double& world_x,
	                                        double& world_y)
	{
		if (item.effect_index >= 0)
		{
			const auto effect = static_cast<std::size_t>(item.effect_index);
			// An effect that draws no shadow must not claim a light, or its lamp pays for an empty mask every frame.
			if (!m_effects.world_sprite_casts_shadow(effect))
			{
				return false;
			}
			m_effects.world_sprite_anchor(effect, world_x, world_y);
			return true;
		}
		if (item.spell_index >= 0)
		{
			// The same for a spell layer; it answers per layer, so at worst it costs one empty pass.
			const auto spell = static_cast<std::size_t>(item.spell_index);
			if (!m_spells.world_sprite_casts_shadow(spell))
			{
				return false;
			}
			m_spells.world_sprite_anchor(spell, world_x, world_y);
			return true;
		}
		if (item.arrow_index >= 0)
		{
			// an arrow casts from the ground point under it; its height displaces the shadow at the draw
			const world_point ground = arrow_position(m_arrow_shots[static_cast<std::size_t>(item.arrow_index)]).ground;
			world_x = ground.x;
			world_y = ground.y;
			return true;
		}
		if (item.object != nullptr)
		{
			if (!object_shadows::casts(item.object->display_id))
			{
				return false; // decals, building parts and flat walk-on structures cast none
			}
			world_x = item.object->tile_x * tile_pixels + tile_pixels / 2.0;
			world_y = item.object->tile_y * tile_pixels + tile_pixels / 2.0;
			return true;
		}
		if (item.entity != nullptr)
		{
			const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
			world_x = center.x;
			world_y = center.y;
			return true;
		}
		return false;
	}

	void in_game_screen::gather_fixture_lights(double extra_seconds)
	{
		// A lamp is on or off (user, 2026-07-29), switched at nightfall with hysteresis so a clock nudge cannot blink
		// it; objects and tiles share the one switch.
		constexpr double lamp_light_night = 0.35; // dark enough that the lamps are struck
		constexpr double lamp_douse_night = 0.28; // and light enough, again, that they are put out
		const double night = 1.0 - m_light.time_strength();
		m_object_lights_on = m_object_lights_on ? night > lamp_douse_night : night >= lamp_light_night;
		if (!m_object_lights_on)
		{
			return;
		}
		gather_object_lights(extra_seconds);
		gather_tile_lights();
	}

	std::optional<double> in_game_screen::light_clock_pin() const
	{
#ifdef DEF_CLAUDE_TESTING
		return m_light_clock_pin;
#else
		return std::nullopt;
#endif
	}

	double in_game_screen::light_flicker_seconds() const
	{
		return light_clock_pin().value_or(m_ambient_life_seconds);
	}

	double in_game_screen::light_frame_seconds(double extra_seconds) const
	{
		return light_clock_pin().value_or(m_ambient_life_seconds + extra_seconds);
	}

	light_emitter in_game_screen::make_emitter(const light_emitters::light_source_def& light, double art_left,
	                                           double art_top, const fixture_depth& depth) const
	{
		// a lamp's flicker phase from its position, so neighbours never pulse in unison; the sway reads the same
		// curve at its own rate and offset
		constexpr double flicker_seed_per_x = 0.017;
		constexpr double flicker_seed_per_y = 0.011;
		constexpr double sway_rate = 0.83;
		light_emitter emitter;
		emitter.world_x = art_left + light.ambient_x;
		emitter.world_y = art_top + light.ambient_y;
		// how far the flame sits above the pool it casts - the authored gap between the emitter and its ground
		// centre, which is what a lamp's shadow length is derived from
		emitter.height = static_cast<double>(light.ambient_y - light.y);
		// the flame's own column, as the painter places it; zero when it stands over its pool
		emitter.source_offset_x = static_cast<double>(light.x - light.ambient_x);
		// A multi-tile object sorts on its own tile, so all of a post's heads share one depth.
		emitter.depth_tile_y = depth.tile_y;
		emitter.depth_tile_x = depth.tile_x;
		emitter.depth_row_override = depth.row_override;
		if (depth.source_floor_row)
		{
			const double pool_row = depth.row_override.value_or(emitter.world_y / tile_pixels);
			emitter.source_depth_row = std::max(pool_row, *depth.source_floor_row);
		}
		emitter.shape = light_shape::radial;
		// Both axes: the pool is an ellipse because the ground is seen at an angle.
		emitter.radius = light.ambient_radius_x;
		emitter.radius_y = light.ambient_radius_y;
		emitter.tint = light.tint;
		// The flame's strength (halo and core) and the pool's own (pool, beam rung, shadow claim); no night term.
		emitter.intensity = light.brightness;
		emitter.pool_scale = light.pool_brightness;
		emitter.visible_source = true; // there is a flame in the glass, and it should show
		// The authored rules; each default is what every fixture did before they could be authored.
		emitter.produces_shadows = light.casts_shadows;
		emitter.occludable = light.hidden_by_sprites;
		emitter.hard_edged = light.pool_rim;
		// THE FITTING, not just the flame: which way it throws, how tight its own glow is, and how it sways.
		emitter.cone_degrees = light.cone_degrees;
		emitter.cone_facing_degrees = light.cone_facing_degrees;
		emitter.cone_softness = light.cone_softness;
		emitter.halo_radius = light.halo_radius;
		if (light.halo_tint_authored)
		{
			emitter.halo_tint = light.halo_tint;
		}
		if (light.flicker > 0.0f || light.flicker_sway_degrees > 0.0f)
		{
			const double t = light_flicker_seconds() / light.flicker_seconds;
			const double seed = emitter.world_x * flicker_seed_per_x + emitter.world_y * flicker_seed_per_y;
			// BRIGHTNESS ONLY - see light_emitter::flicker_scale. Multiplying `intensity` here is what made the
			// beam's quantised plateau hop rungs and the pool appear to change size.
			emitter.flicker_scale = static_cast<float>(1.0 + light.flicker * flame_noise(t + seed));
			emitter.cone_facing_degrees += static_cast<float>(
				light.flicker_sway_degrees * flame_noise(t * sway_rate + seed + flame_sway_phase));
		}
		return emitter;
	}

	void in_game_screen::gather_object_lights(double extra_seconds)
	{
		// Not culled here: an off-view lamp may still claim the shadow of a caster that falls into view, so it stays in
		// the list and its pool and flame are skipped at the draw instead (light_box_in_view).
		const double frame_seconds = light_frame_seconds(extra_seconds);
		for (const auto& [object_id, object] : m_map_objects)
		{
			const light_emitters::object_lights* lights = light_emitters::find(object.display_id);
			if (lights == nullptr)
			{
				continue;
			}
			// the frame the object draws now, so an animated fixture's light follows its art (decision 4)
			const object_art_ref art_ref = object_art_of(object.display_id, object.is_stump());
			const std::size_t frame_now = object_frame_now(object, art_ref, frame_seconds);
			const hb::shared::sprite_sheet::sprite_frame frame = art_ref.art->get_frame(frame_now);
			const std::size_t frame_offset = frame_now - art_ref.frame;
			// the art's top-left = tile anchor + this frame's own pivot; the flame and the pool centre are art-local
			const double art_left = object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x;
			const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
			// the flame is part of the object's art, stamped at its tile centre: it must not hide behind itself
			const fixture_depth depth{object.tile_x, object.tile_y, std::nullopt,
			                          object.tile_y + depth_tile_center_row};
			for (const light_emitters::authored_light& source : lights->sources)
			{
				m_lights.push(make_emitter(source.at_frame(frame_offset), art_left, art_top, depth));
			}
		}
	}

	void in_game_screen::gather_tile_lights()
	{
		// a reload swapped the store under the scan's pointers: rescan before reading any of them
		if (m_tile_lights_generation != light_emitters::generation())
		{
			scan_tile_lights();
		}
		if (m_tile_lights.empty())
		{
			return;
		}
		const double margin = m_tile_light_reach_pixels + light_cull_caster_margin_pixels;
		const double view_left = m_camera.to_world_x(0) - margin;
		const double view_right = m_camera.to_world_x(m_camera.view_width()) + margin;
		const double view_top = m_camera.to_world_y(0) - margin;
		const double view_bottom = m_camera.to_world_y(m_camera.view_height()) + margin;
		const auto first_row = static_cast<int>(std::floor(view_top / tile_pixels));
		const auto last_row = static_cast<int>(std::floor(view_bottom / tile_pixels));
		auto spot = std::ranges::lower_bound(m_tile_lights, first_row, {}, &tile_light_spot::tile_y);
		for (; spot != m_tile_lights.end() && spot->tile_y <= last_row; ++spot)
		{
			const double art_left = static_cast<double>(spot->tile_x) * tile_pixels;
			const double art_top = static_cast<double>(spot->tile_y) * tile_pixels;
			if (art_left + tile_pixels < view_left || art_left > view_right)
			{
				continue;
			}
			for (std::size_t index = 0; index < spot->lights->sources.size(); ++index)
			{
				// a tile never animates: frame 0, which a `frames` entry may still override
				const fixture_depth depth{spot->tile_x, spot->tile_y, spot->depth_rows[index], std::nullopt};
				m_lights.push(make_emitter(spot->lights->sources[index].at_frame(0), art_left, art_top, depth));
			}
		}
	}

	double in_game_screen::wall_depth_row(int anchor_x, int anchor_y, const light_emitters::light_source_def& light) const
	{
		const auto cell_of = [](int offset)
		{
			return static_cast<int>(std::floor(static_cast<double>(offset) / tile_pixels));
		};
		if (light.depth_row)
		{
			return static_cast<double>(anchor_y + *light.depth_row);
		}
		// the wall is the blocked run under the flame; the first walkable row is the floor in front of it
		const int column = anchor_x + cell_of(light.x);
		const int flame_row = anchor_y + cell_of(light.y);
		int row = flame_row;
		while (row - flame_row < wall_depth_search_rows && m_map.in_bounds(column, row)
		       && (m_map.attributes[m_map.index(column, row)] & game::map_flags::blocked) != 0)
		{
			++row;
		}
		return static_cast<double>(row);
	}

	double in_game_screen::tile_light_reach(const light_emitters::light_source_def& light)
	{
		const int offset = std::max({std::abs(light.x), std::abs(light.y), std::abs(light.ambient_x),
		                             std::abs(light.ambient_y)});
		// the same box the draw cull tests: the flicker's widest reach, a coned quad's rotation
		const double pool = std::max(light.ambient_radius_x, light.ambient_radius_y) * flicker_reach_bound
		                    * static_cast<double>(cone_quad_box_bound);
		const double flame =
			std::max({static_cast<double>(light.halo_radius), static_cast<double>(source_halo_radius),
			          static_cast<double>(source_core_radius)});
		return offset + std::max(pool, flame);
	}

	void in_game_screen::scan_tile_lights()
	{
		m_tile_lights.clear();
		m_tile_light_reach_pixels = 0.0;
		m_tile_lights_generation = light_emitters::generation();
		// decision 7: an indoor map takes the natural map light only; a map that did not load has no cells to light
		if (!m_map_ready || m_map_light == map_environment::map_light::indoor || m_map.width <= 0 || m_map.height <= 0
		    || m_map.tile_id.size() != static_cast<std::size_t>(m_map.width) * static_cast<std::size_t>(m_map.height))
		{
			return;
		}
		const std::span<const light_emitters::map_spot> spots = light_emitters::spots_on(m_map_name);
		if (!light_emitters::any_tile_lights() && spots.empty())
		{
			return;
		}
		const auto scan_start = std::chrono::steady_clock::now();
		// row-major, so the list comes out sorted by row, then column
		const std::span<const std::uint8_t> lit = light_emitters::lit_tile_flags();
		if (!lit.empty())
		{
			for (int tile_y = 0; tile_y < m_map.height; ++tile_y)
			{
				for (int tile_x = 0; tile_x < m_map.width; ++tile_x)
				{
					const std::uint16_t tile_id = m_map.tile_id[m_map.index(tile_x, tile_y)];
					if (lit[tile_id] != 0)
					{
						m_tile_lights.push_back({tile_x, tile_y, light_emitters::find_tile(tile_id), {}});
					}
				}
			}
		}
		// a map spot wins over the tile light at its cell; an empty one leaves the cell dark
		const auto cell_order = [](const tile_light_spot& spot)
		{
			return std::pair{spot.tile_y, spot.tile_x};
		};
		for (const light_emitters::map_spot& spot : spots)
		{
			if (!m_map.in_bounds(spot.tile_x, spot.tile_y))
			{
				hb::log::warning("light emitters: map {} spot ({},{}) is outside the {}x{} map - ignored", m_map_name,
				                 spot.tile_x, spot.tile_y, m_map.width, m_map.height);
				continue;
			}
			const std::pair cell{spot.tile_y, spot.tile_x};
			auto at = std::ranges::lower_bound(m_tile_lights, cell, {}, cell_order);
			if (at != m_tile_lights.end() && cell_order(*at) == cell)
			{
				at = m_tile_lights.erase(at);
			}
			if (!spot.lights.sources.empty())
			{
				m_tile_lights.insert(at, {spot.tile_x, spot.tile_y, &spot.lights, {}});
			}
		}
		for (tile_light_spot& spot : m_tile_lights)
		{
			spot.depth_rows.reserve(spot.lights->sources.size());
			for (const light_emitters::authored_light& source : spot.lights->sources)
			{
				const light_emitters::light_source_def& light = source.at_frame(0);
				spot.depth_rows.push_back(wall_depth_row(spot.tile_x, spot.tile_y, light));
				m_tile_light_reach_pixels = std::max(m_tile_light_reach_pixels, tile_light_reach(light));
			}
		}
		const double scan_ms =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - scan_start).count();
		if (scan_ms > tile_light_scan_report_ms)
		{
			hb::log::info("tile light scan: {:.2f} ms over the {}x{} map '{}', {} lit cell(s)", scan_ms, m_map.width,
			              m_map.height, m_map_name, m_tile_lights.size());
		}
	}

	bool in_game_screen::light_box_in_view(float centre_x, float centre_y, float half_width, float half_height) const
	{
		const float reach_x = half_width + light_cull_slack_pixels;
		const float reach_y = half_height + light_cull_slack_pixels;
		return centre_x + reach_x > 0.0f && centre_x - reach_x < static_cast<float>(m_camera.view_width())
		       && centre_y + reach_y > 0.0f && centre_y - reach_y < static_cast<float>(m_camera.view_height());
	}

	void in_game_screen::gather_status_lights(double extra_seconds)
	{
		// A treated body that shines (user, 2026-09-10): an emitter lifts the night where Berserk stands.
		// No shadows, occludable, not weather-dimmed, soft; centred up the body but compared at the foot row.
		constexpr double flicker_phase_per_id = 0.37;
		// A retired corpse's fade reaches the pool, so the light dissolves with the body (spells.md 4.79).
		const auto push_status_light = [&](const game::entity& subject, bool is_player, const status_overlay_fade& fade,
		                                   std::uint8_t corpse_alpha)
		{
			const status_light& light = fade.light;
			if (!light.enabled || fade.level <= 0.0f || corpse_alpha == 0)
			{
				return;
			}
			const world_point foot = entity_render_center(subject, extra_seconds, tile_pixels);
			light_emitter emitter;
			emitter.world_x = foot.x;
			emitter.world_y = foot.y - light.lift;
			emitter.radius = light.radius;
			emitter.radius_y = light.radius_y;
			// a fitted pool sits on the body's own box, so it never reaches above a small creature's head
			if (light.fit_body > 0.0)
			{
				const entity_hitmask::silhouette_box body = m_hitmask.silhouette_bounds(subject, is_player);
				if (body.valid)
				{
					emitter.world_y = foot.y + (body.top + body.bottom) / 2.0;
					emitter.radius = (body.right - body.left) / 2.0 * light.fit_body;
					emitter.radius_y = (body.bottom - body.top) / 2.0 * light.fit_body;
				}
			}
			emitter.depth_row_override = foot.y / tile_pixels;
			emitter.depth_tile_y = subject.tile_y();
			emitter.depth_tile_x = subject.tile_x();
			emitter.shape = light_shape::radial;
			emitter.tint = light.tint;
			emitter.intensity = static_cast<float>(light.intensity * static_cast<double>(fade.level) *
			                                       (static_cast<double>(corpse_alpha) / entity_opaque_alpha));
			if (light.flicker > 0.0)
			{
				// BRIGHTNESS ONLY - light_emitter::flicker_scale, never `intensity`, exactly as the lamps do it
				const double phase = static_cast<double>(subject.id()) * flicker_phase_per_id;
				emitter.flicker_scale = static_cast<float>(
					1.0 + light.flicker * flame_noise(m_ambient_life_seconds / light.flicker_seconds + phase));
			}
			emitter.produces_shadows = false;
			emitter.occludable = true;
			emitter.weather_dimmed = false;
			emitter.hard_edged = false;
			emitter.directional = false; // the body's own glow: it has no side to come from
			m_lights.push(emitter);
		};
		for (const auto& remote : m_remote_entities)
		{
			if (remote.second.sim != nullptr)
			{
				const std::uint8_t corpse_alpha = corpse_alpha_of(remote.second.fade_elapsed);
				const bool is_player = !remote.second.is_creature;
				push_status_light(*remote.second.sim, is_player, remote.second.status_fade, corpse_alpha);
				push_status_light(*remote.second.sim, is_player, remote.second.status_veil_fade, corpse_alpha);
			}
		}
		// the local body is never a retired corpse - it holds its dying pose until the revive warp
		push_status_light(m_player, true, m_player_status_fade, entity_opaque_alpha);
		push_status_light(m_player, true, m_player_status_veil_fade, entity_opaque_alpha);
	}

	void in_game_screen::gather_worn_glow_lights(double extra_seconds)
	{
		// HB-0869: the ability aura queues its sprite for the light layer (its light is the effect's own effects.json
		// block). HB-0870: a worn glow's light is not gathered here - the worn piece queues its own footprint as it
		// draws (player_renderer::draw_worn_piece) and worn_glow_layer lays it into the light layer.
		m_ability_auras.begin_frame();
		const auto light_wearer = [&](const game::entity& subject, std::uint8_t aura,
		                                  std::chrono::steady_clock::time_point since, std::uint8_t fade_alpha)
		{
			if (fade_alpha == 0)
			{
				return; // an invisible (veiled) wearer shows no aura, as the body does
			}
			// the aura: its sprite and its effects.json light go through m_ability_auras (a lit sheet only)
			const ability_aura_sheet* sheet = ability_aura_sheet_of(aura);
			if (sheet != nullptr && sheet->art != nullptr && sheet->lit)
			{
				const auto since_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
					std::chrono::steady_clock::now() - since).count();
				const world_point foot = entity_render_center(subject, extra_seconds, tile_pixels);
				// a lit aura draws in the light layer's spill pass, over bodies rather than depth-sorted with them
				// (accepted, as for every other lit effect)
				m_ability_auras.add({sheet->key,
				                     sheet->art->frame_start + ability_aura_frame(aura, since_ms, sheet->art->frame_count),
				                     foot.x, foot.y, fade_alpha});
			}
		};
		for (const auto& remote : m_remote_entities)
		{
			if (remote.second.sim != nullptr && !remote.second.is_creature && !remote.second.dead)
			{
				light_wearer(*remote.second.sim, remote.second.ability_aura, remote.second.ability_aura_since,
				            status_body_alpha_of(remote.second.status_veil_fade));
			}
		}
		if (!m_player_dead)
		{
			light_wearer(m_player, m_player_ability_aura, m_player_ability_aura_since,
			            status_body_alpha_of(m_player_status_veil_fade));
		}
	}

	void in_game_screen::gather_firefly_lights(double extra_seconds)
	{
		// Fireflies emit; they ride the night ramp, not the lamp switch.
		const double night = 1.0 - m_light.time_strength();
		if (night <= firefly_light_night_floor)
		{
			return;
		}
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		// The camera's zoomed extents, not the 640x480 native view.
		const int view_w = m_camera.view_width();
		const int view_h = m_camera.view_height();
		for (const auto& [object_id, object] : m_map_objects)
		{
			if (!object_animations::is_tree(object.display_id) || object.is_stump())
			{
				continue;
			}
			// Culled to the view: trees are dense, unlike lamps.
			const int anchor_x = origin_x + object.tile_x * tile_pixels - object_anchor_offset;
			const int anchor_y = origin_y + object.tile_y * tile_pixels - object_anchor_offset;
			if (anchor_x < -firefly_cull_margin || anchor_x > view_w + firefly_cull_margin
			    || anchor_y < -firefly_cull_margin || anchor_y > view_h + firefly_cull_margin)
			{
				continue;
			}
			const object_art_ref art_ref = object_art_of(object.display_id);
			const hb::shared::sprite_sheet::sprite_frame frame = art_ref.art->get_frame(art_ref.frame);
			// the SAME phase and clock the drawn bugs use, so the light is on the bug rather than near it -
			// this is the whole point of fireflies::evaluate being a pure function of (tree, bug, time)
			const double tree_phase = tree_phase_of(object.tile_x, object.tile_y);
			const double art_left = object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x;
			const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
			const double time = m_ambient_life_seconds + extra_seconds;
			const int bug_count = fireflies::count_for(frame.width);
			for (int bug = 0; bug < bug_count; ++bug)
			{
				const fireflies::spot head =
					fireflies::evaluate(tree_phase, bug, time, frame.width, frame.height);
				// a bug spends most of its cycle dim (the blink is a cubed sine); below this it is not worth
				// an emitter, which is what keeps a wood affordable
				if (head.brightness < firefly_light_blink_floor)
				{
					continue;
				}
				light_emitter emitter;
				emitter.world_x = art_left + head.x;
				emitter.world_y = art_top + head.y;
				emitter.depth_tile_y = object.tile_y;
				emitter.depth_tile_x = object.tile_x;
				// A bug sorts at its own sub-tile row around the tree's stamped row (tile centre), so its tree occludes
				// it.
				emitter.depth_row_override = object.tile_y + depth_tile_center_row
				    + static_cast<double>(head.depth_offset) / tile_pixels;
				emitter.shape = light_shape::radial;
				emitter.radius = firefly_light_radius;
				emitter.radius_y = firefly_light_radius; // round: it hangs in the air, it is not a ground pool
				emitter.tint = firefly_night_color;
				// brightness follows the blink the drawn bug is already doing, and fades out with the night
				emitter.intensity =
					static_cast<float>(firefly_light_intensity * head.brightness * std::min(1.0, night));
				emitter.visible_source = false; // the ember itself is drawn in the object pass, not here
				m_lights.push(emitter);
			}
		}
	}

	// The shadow field draws into the light buffer, after the celestial fills and before local pools,
	// so a lamp fills a shadow in; the product is unchanged since multiplication commutes.
	void in_game_screen::draw_world_shadows(renderer& target, double extra_seconds, int source)
	{
		// the shadow style, read live so the 'o' toggle takes effect immediately.
		const shadow_mode shadow = m_context.graphics.shadow;
		if (shadow == shadow_mode::off)
		{
			return;
		}
		constexpr color unshadowed = untinted_color;
		if (source == celestial_shadow_source)
		{
			// under the casters, so each one stamped below is never darkened by a pool it stands in
			draw_airborne_shadow_pools(target);
			draw_pet_shadow_pools(target);
		}
		for (const draw_item& item : m_draw_items)
		{
			// Interleaved in depth order as the original: each caster's band, then its footprint stamped back to white.
			if (item.shadow_source == source && item.shadow_cast.strength > 0.0f)
			{
				// A lamp's mask stacks the band: one pass removes only ~25%, but a solid body blocks nearly all of a
				// beam.
				const int passes = source == celestial_shadow_source ? 1 : local_shadow_occlusion_passes;
				for (int pass = 0; pass < passes; ++pass)
				{
					draw_caster_shadow(target, item, extra_seconds, shadow);
				}
			}
			// The footprint includes worn gear (a cape pokes past the body), so none of it sits in its own shadow.
			// Off-view art has nothing to stamp back (HB-0340: in the list for its shadow alone).
			if (!item.shadow_only)
			{
				stamp_caster_silhouette(target, item, extra_seconds, worn_of(item), unshadowed);
			}
		}
	}

	void in_game_screen::draw_airborne_shadow_pools(renderer& target)
	{
		spell_player::airborne_body body;
		for (std::size_t index = 0; index < m_spells.world_sprite_count(); ++index)
		{
			if (m_spells.world_sprite_airborne_unlit(index, body))
			{
				draw_airborne_shadow_pool(target, body);
			}
		}
	}

	void in_game_screen::draw_airborne_shadow_pool(renderer& target, const spell_player::airborne_body& body)
	{
		if (m_soft_glow == nullptr || body.lift <= 0.0 || body.half_width <= 0.0)
		{
			return;
		}
		// the sky's strength here, so it fades with the day like every other celestial shadow
		const double sky = std::clamp(static_cast<double>(m_light.projection_at(body.ground.x, body.ground.y).strength),
		                              0.0, 1.0);
		const double radius_x = body.half_width + body.lift * airborne_shadow_reach_per_lift;
		const double spread = body.half_width / radius_x; // area-conserving: twice as wide, a quarter as dark
		const double opacity = shadow_darkness * sky * airborne_shadow_peak * spread * spread;
		if (opacity < airborne_shadow_min_opacity)
		{
			return;
		}
		// a round contact shade lying on the ground, foreshortened like every pool
		const double radius_y = radius_x * light_ground_iso_ratio;
		const double centre_x = m_camera.to_screen_x(body.ground.x);
		const double centre_y = m_camera.to_screen_y(body.ground.y);
		const auto alpha = static_cast<std::uint8_t>(std::clamp<std::int32_t>(
			static_cast<std::int32_t>(std::lround(opacity * channel_max)), 0, channel_max));
		const rect glow_source{0, 0, night_glow_texture_size, night_glow_texture_size};
		target.draw_tinted_scaled(*m_soft_glow, glow_source, static_cast<float>(centre_x - radius_x),
		                          static_cast<float>(centre_y - radius_y), static_cast<float>(radius_x * 2.0),
		                          static_cast<float>(radius_y * 2.0), ui_colors::at_alpha(unlit_color, alpha));
	}

	// Whether any caster on screen is claimed by this light; a lamp with nobody under it needs no mask.
	bool in_game_screen::has_shadow_casters(int source) const
	{
		// HB-0884: build_draw_items flags each light a caster claims, the waiting spell layers included
		return source >= 0 && static_cast<std::size_t>(source) < m_light_has_casters.size()
		       && m_light_has_casters[static_cast<std::size_t>(source)] != 0;
	}

	// One caster's band into the shadow mask.
	void in_game_screen::draw_caster_shadow(renderer& target, const draw_item& item, double extra_seconds,
	                                        shadow_mode shadow)
	{
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		{
			if (item.effect_index >= 0)
			{
				m_effects.draw_world_shadow(static_cast<std::size_t>(item.effect_index), target, m_camera,
				                            item.shadow_cast);
			}
			else if (item.spell_index >= 0)
			{
				m_spells.draw_world_shadow(static_cast<std::size_t>(item.spell_index), target, m_camera,
				                           item.shadow_cast);
			}
			else if (item.arrow_index >= 0)
			{
				draw_arrow_shadow(target, m_arrow_shots[static_cast<std::size_t>(item.arrow_index)], item.shadow_cast);
			}
			else if (item.object != nullptr)
			{
				// only a listed object reaches here (caster_world_point); its knobs move and reshape the band
				const object_shadows::caster* knobs = object_shadows::find(item.object->display_id);
				if (knobs == nullptr)
				{
					return;
				}
				const object_art_ref art_ref = object_art_of(item.object->display_id, item.object->is_stump());
				if (art_ref.shadows == nullptr)
				{
					return; // HB-0750: a stump-less felled tree casts nothing
				}
				const int anchor_x =
					origin_x + item.object->tile_x * tile_pixels - object_anchor_offset + knobs->offset_x;
				const int anchor_y =
					origin_y + item.object->tile_y * tile_pixels - object_anchor_offset + knobs->offset_y;
				art_ref.shadows->draw(target, shadow, art_ref.sheet, art_ref.frame, anchor_x, anchor_y,
				                      item.shadow_cast, object_shadows::bake_knobs_of(*knobs));
			}
			else if (item.entity != nullptr && item.status_casts_shadow)
			{
				// An invisible body casts nothing (1999: `!bInv`, Game.cpp:8615); authored per record as casts_shadow.
				const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
				entity_renderer& compositor = item.is_creature ? m_context.creatures : m_context.entities;
				compositor.draw_shadow(*item.entity, m_camera.to_screen_x(center.x),
				                       m_camera.to_screen_y(center.y), shadow, item.shadow_cast);
			}
		}
	}

	// A caster's upright footprint stamped into a mask; the shadow mask passes no gear, the depth stamp does.
	void in_game_screen::stamp_caster_silhouette(renderer& target, const draw_item& item, double extra_seconds,
	                                             std::span<const equipped_visual> worn, const color& tint)
	{
		if (item.object != nullptr)
		{
			// the canopy's current wind frame, so the mask hole and depth stamp move with the drawn tree
			const object_art_ref art_ref = object_art_of(item.object->display_id, item.object->is_stump());
			const std::size_t frame =
				object_frame_now(*item.object, art_ref, m_ambient_life_seconds + extra_seconds);
			if (art_ref.shadows == nullptr)
			{
				return; // HB-0750: a stump-less felled tree stamps nothing
			}
			art_ref.shadows->draw_silhouette(
				target, art_ref.sheet, frame,
				m_camera.origin_x() + item.object->tile_x * tile_pixels - object_anchor_offset,
				m_camera.origin_y() + item.object->tile_y * tile_pixels - object_anchor_offset, tint);
		}
		else if (item.entity != nullptr)
		{
			const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
			entity_renderer& compositor = item.is_creature ? m_context.creatures : m_context.entities;
			// ALPHA-OVER, always: this stamp is a MASK (the shadow hole, the depth value), not a look. An
			// additive one would add its value to whatever the buffer held instead of replacing it.
			compositor.draw_silhouette(*item.entity, worn, m_camera.to_screen_x(center.x),
			                           m_camera.to_screen_y(center.y), tint, tint_blend::alpha);
		}
	}

	// One cone mask per (angle, softness, tier shape); the tier is in the key because it is in the bake.
	// The facing is not: it is applied by rotating the quad.
	const texture* in_game_screen::cone_glow_for(renderer& target, const light_emitter& emitter, int tier_bucket)
	{
		if (emitter.cone_degrees >= full_circle_degrees)
		{
			return nullptr; // throws everywhere: that is the plain radial glow, not a cone
		}
		constexpr int cone_angle_quantum = 5;    // degrees per distinct bake
		constexpr int cone_softness_steps = 10;  // and softness to a tenth
		const int angle_key =
			std::clamp(static_cast<int>(emitter.cone_degrees) / cone_angle_quantum, 1,
			           static_cast<int>(full_circle_degrees) / cone_angle_quantum);
		const int soft_key = std::clamp(static_cast<int>(emitter.cone_softness * cone_softness_steps), 0,
		                                cone_softness_steps);
		const int shape_key = std::clamp(tier_bucket, 0, cone_field_bucket);
		const int key = (angle_key * (cone_softness_steps + 1) + soft_key) * cone_tier_buckets + shape_key;
		if (const auto found = m_cone_glows.find(key); found != m_cone_glows.end())
		{
			return found->second.get();
		}
		// A bucket becomes its plateau and power here and nowhere else, so key and texture always agree.
		const bool is_field = shape_key == cone_field_bucket;
		const double plateau = is_field ? 0.0 : beam_plateau_for_rung(shape_key);
		const double power = is_field ? pool_field_power : pool_beam_power;
		auto baked = make_cone_glow(target, night_glow_texture_size,
		                            static_cast<double>(angle_key * cone_angle_quantum),
		                            static_cast<double>(soft_key) / cone_softness_steps, plateau, power);
		const texture* raw = baked.get();
		m_cone_glows.emplace(key, std::move(baked));
		return raw;
	}

	// One path emitter's light: a quad per segment, brightest on the axis; `amount` is this tier's share.
	void in_game_screen::draw_channel_light(renderer& target, const light_emitter& emitter, double amount)
	{
		const std::span<const world_point> path = m_lights.path_of(emitter);
		if (path.size() < 2 || m_channel_glow == nullptr || amount <= 0.0)
		{
			return;
		}
		// spent as whole passes so a channel brighter than one 8-bit tint keeps its COLOUR rather than
		// clamping to white - the same overdrive every other light here uses
		const auto [channel_tint, channel_passes] = overdriven(emitter.tint, static_cast<float>(amount));
		if (channel_passes <= 0)
		{
			return;
		}
		const auto half = static_cast<double>(emitter.radius);

		// Thin the path first, so each segment is long enough to read as ribbon rather than a fan of slabs.
		m_channel_spine.clear();
		const double min_step = half * channel_min_step_per_half_width;
		const auto to_screen = [this](const world_point& p)
		{
			return world_point{static_cast<double>(m_camera.to_screen_x(p.x)),
			                   static_cast<double>(m_camera.to_screen_y(p.y))};
		};
		m_channel_spine.push_back(to_screen(path.front()));
		for (std::size_t i = 1; i + 1 < path.size(); ++i)
		{
			const world_point candidate = to_screen(path[i]);
			if (std::hypot(candidate.x - m_channel_spine.back().x, candidate.y - m_channel_spine.back().y)
			    >= min_step)
			{
				m_channel_spine.push_back(candidate);
			}
		}
		m_channel_spine.push_back(to_screen(path.back()));
		if (m_channel_spine.size() < 2)
		{
			return;
		}

		// Mitred normals, so consecutive quads share corners with no gaps or overlaps at bends.
		const rect strip{0, 0, night_glow_texture_size, night_glow_texture_size};
		const auto normal_between = [](const world_point& a, const world_point& b, double& nx, double& ny)
		{
			const double dx = b.x - a.x;
			const double dy = b.y - a.y;
			const double len = std::hypot(dx, dy);
			if (len <= 0.0)
			{
				nx = 0.0;
				ny = 0.0;
				return false;
			}
			nx = -dy / len;
			ny = dx / len;
			return true;
		};
		// A member buffer so a bolt allocates nothing; assign keeps the zero default a doubled-back vertex needs.
		m_channel_normals.assign(m_channel_spine.size(), world_point{0.0, 0.0});
		std::vector<world_point>& normals = m_channel_normals;
		for (std::size_t i = 0; i < m_channel_spine.size(); ++i)
		{
			double back_x = 0.0;
			double back_y = 0.0;
			double ahead_x = 0.0;
			double ahead_y = 0.0;
			if (i > 0)
			{
				normal_between(m_channel_spine[i - 1], m_channel_spine[i], back_x, back_y);
			}
			if (i + 1 < m_channel_spine.size())
			{
				normal_between(m_channel_spine[i], m_channel_spine[i + 1], ahead_x, ahead_y);
			}
			double nx = back_x + ahead_x;
			double ny = back_y + ahead_y;
			const double len = std::hypot(nx, ny);
			if (len <= 0.0)
			{
				continue; // a doubled-back vertex has no meaningful side; it contributes no width
			}
			normals[i] = world_point{nx / len * half, ny / len * half};
		}

		for (std::size_t seg = 0; seg + 1 < m_channel_spine.size(); ++seg)
		{
			const world_point& a = m_channel_spine[seg];
			const world_point& b = m_channel_spine[seg + 1];
			const world_point& na = normals[seg];
			const world_point& nb = normals[seg + 1];
			const quad_corners xs{static_cast<float>(a.x - na.x), static_cast<float>(b.x - nb.x),
			                      static_cast<float>(b.x + nb.x), static_cast<float>(a.x + na.x)};
			const quad_corners ys{static_cast<float>(a.y - na.y), static_cast<float>(b.y - nb.y),
			                      static_cast<float>(b.y + nb.y), static_cast<float>(a.y + na.y)};
			for (int pass = 0; pass < channel_passes; ++pass)
			{
				target.draw_quad_additive(*m_channel_glow, strip, xs, ys, channel_tint);
			}
		}
	}

	// The depth stamp: the sorted list stamped again as white footprints tinted with each item's sort row.
	// Ground is not stamped (the compare derives it from the pixel); effects are skipped by the stamp itself.
	void in_game_screen::draw_world_depth(renderer& target, double extra_seconds)
	{
		// the row the encoding is relative to: the tile at the view's own origin
		const int view_tile_y = depth_view_tile_y();
		// HB-0803: the ground-layer objects first, marked like a dropped item, so everything sorted stamps over them
		if (m_grass_live)
		{
			stamp_ground_layer_objects(target, extra_seconds);
		}
		for (const draw_item& item : m_draw_items)
		{
			if (item.shadow_only)
			{
				continue; // in the list for its shadow alone; its art is off-view
			}
			// HB-0341: a large object stamps each tile column at its own row, so a light between its walls is cut by
			// the wall in front of it rather than by the whole building
			if (item.occluder_index >= 0 && m_walk_behind_live)
			{
				const walk_behind_occluder& occluder =
					m_walk_behind_occluders[static_cast<std::size_t>(item.occluder_index)];
				if (target.begin_column_depth(object_column_rows(occluder, view_tile_y)))
				{
					// the shader writes the rows; the tint carries the coverage and, in blue, the grass-root flag and the
					// grass edge intrusion (HB-0808)
					color column_tint = untinted_color;
					column_tint.b = item.object != nullptr ? grass_object_blue(*item.object) : grass_roots_open;
					stamp_caster_silhouette(target, item, extra_seconds, {}, column_tint);
					target.end_column_depth();
					continue;
				}
			}
			// HB-0745: a dropped item marks its pixels so no grass blade draws over it (user, 2026-10-24: items "sit
			// ontop of the grass"); a body sorted after it stamps over the mark where it covers the item
			if (item.ground != nullptr)
			{
				if (m_grass_live)
				{
					stamp_ground_item(target, *item.ground);
				}
				continue;
			}
			// An entity's row is its real position, an object's its tile centre: one origin for the whole buffer.
			const world_point center = item.entity != nullptr ? entity_render_center(*item.entity, extra_seconds,
			                                                                         tile_pixels)
			                                                  : world_point{};
			const double row = item.entity != nullptr ? center.y / tile_pixels
			                                          : static_cast<double>(item.tile_y) + depth_tile_center_row;
			// A character's stamp is cut where a nearer column covers it, so the light agrees with the picture; the
			// stamp keeps the plain discard, since the bubble is a picture, not a depth.
			const std::size_t item_index = static_cast<std::size_t>(&item - m_draw_items.data());
			const bool tested = item.entity != nullptr && item.draw_band != corpse_draw_band
			                    && begin_subject_walk_behind(target, center, view_tile_y, item_index, false);
			// Back to front, so each pixel holds the visible row; with the gear, unlike the shadow mask.
			color stamp_tint = depth_tint_for(row, view_tile_y);
			if (item.object != nullptr)
			{
				// HB-0742: whether grass roots under this art; HB-0808: how far grass reaches over its lower edge
				stamp_tint.b = grass_object_blue(*item.object);
			}
			else if (item.entity != nullptr)
			{
				stamp_tint.b = grass_body_mark; // HB-0747: the blades a body presses stay under it
			}
			stamp_caster_silhouette(target, item, extra_seconds, worn_of(item), stamp_tint);
			if (tested)
			{
				target.end_stamp_test();
			}
		}
	}

	void in_game_screen::draw_world_order(renderer& target, double extra_seconds)
	{
		if (m_output_held_items.empty() || !target.begin_order_stamp())
		{
			return;
		}
		const int view_tile_y = depth_view_tile_y();
		// Each pixel keeps one code, the last written. Every see-through drawer (translucent, fading, bubble-faded)
		// stamps first and every solid one after, so a see-through drawer in front never replaces the code of a solid
		// one behind it (the body would show through the solid art). The cost: where both cover a pixel, a body
		// between the two is not dimmed by the see-through one.
		constexpr std::array solid_passes{false, true};
		for (const bool solid_pass : solid_passes)
		{
			// only what the sprite pass drew after the first held body can cover one; a held body is drawn by the
			// composite itself, in this same order, so it never stamps
			std::size_t next_held = 0;
			for (std::size_t index = m_output_held_items.front() + 1; index < m_draw_items.size(); ++index)
			{
				while (next_held < m_output_held_items.size() && m_output_held_items[next_held] < index)
				{
					++next_held;
				}
				if (next_held < m_output_held_items.size() && m_output_held_items[next_held] == index)
				{
					continue;
				}
				const draw_item& item = m_draw_items[index];
				// in the list for its shadow alone, or effect art the composite's late layer draws over the bodies
				if (item.shadow_only || (m_effects_after_grass && is_effect_art(item)))
				{
					continue;
				}
				if (item.ground != nullptr)
				{
					// loot on a corpse's tile sits over it, grass or none
					if (solid_pass)
					{
						target.set_order_subject(false, 0.0f);
						stamp_ground_item(target, *item.ground, order_stamp_tint(index, false, opaque_alpha),
						                  tint_blend::alpha);
					}
					continue;
				}
				if (item.entity != nullptr)
				{
					// a translucent body (status translucency, a veil, a corpse fading) lets what is behind it through
					const std::uint8_t opacity = entity_body_alpha(item);
					if ((opacity == opaque_alpha) != solid_pass)
					{
						continue;
					}
					// a character as the sprite pass cut it: hidden where a large object's nearer column covers it
					const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
					const bool walk_tested = m_walk_behind_live && item.draw_band != corpse_draw_band;
					target.set_order_subject(walk_tested,
					                         static_cast<float>(depth_row_biased(center.y / tile_pixels, view_tile_y)));
					stamp_caster_silhouette(target, item, extra_seconds, worn_of(item),
					                        order_stamp_tint(index, false, opacity));
					continue;
				}
				if (item.object != nullptr)
				{
					// a depleted node fading, and art the bubble fades, let the body behind through by as much
					const bool faded = item.bubble_fade && m_bubble_amount > 0.0f;
					const std::uint8_t opacity = object_alpha(*item.object);
					if ((!faded && opacity == opaque_alpha) != solid_pass)
					{
						continue;
					}
					target.set_order_subject(false, 0.0f);
					stamp_caster_silhouette(target, item, extra_seconds, {}, order_stamp_tint(index, faded, opacity));
				}
			}
		}
		target.end_order_stamp();
	}

	// HB-0743: inside a live bubble the grass shows through faded art, and the blades draw after every sprite. Its own
	// target, nothing else writes it, and the depth stamp is left as it was. R: the sprite pass's own list, in its order,
	// at each draw's place, shake and fade: red where the fade really ran (m_bubble_faded_items), black for every other
	// object and every body, so whatever is drawn over faded art clears it. Then, added so nothing covers them: B, every
	// other body, dropped item and ground-layer object (each above the grass, HB-0745 / HB-0803), and G, the local
	// player's silhouette (gear included, as the depth stamp has it). Everything is culled to the bubble's grown rect.
	void in_game_screen::draw_player_mask(renderer& target, double extra_seconds)
	{
		constexpr std::uint8_t channel_off = 0;
		constexpr color player_body{channel_off, opaque_alpha, channel_off, opaque_alpha};
		constexpr color other_thing{channel_off, channel_off, opaque_alpha, opaque_alpha};
		// the reveal needs the effects after the grass too (HB-0747), or the revealed blades would cover them
		if (!m_grass_live || !m_effects_after_grass || m_bubble_amount <= 0.0f
		    || m_bubble_player_item >= m_draw_items.size() || m_draw_items[m_bubble_player_item].entity != &m_player
		    || !target.begin_player_mask())
		{
			return;
		}
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		auto next_faded = m_bubble_faded_items.begin();
		for (std::size_t slot = 0; slot < m_draw_items.size(); ++slot)
		{
			const draw_item& item = m_draw_items[slot];
			const bool faded = next_faded != m_bubble_faded_items.end() && *next_faded == slot;
			if (faded)
			{
				++next_faded;
			}
			// effect art draws after the grass; a dropped item goes into B below
			if (item.shadow_only || is_effect_art(item) || item.ground != nullptr)
			{
				continue;
			}
			if (item.object == nullptr)
			{
				mask_body(target, item, extra_seconds, color{channel_off, channel_off, channel_off, opaque_alpha},
				          tint_blend::alpha);
				continue;
			}
			const map_object& object = *item.object;
			const object_art_extent extent = object_art_extent_of(object.display_id, object.is_stump());
			const rect art{origin_x + object.tile_x * tile_pixels + extent.left,
			               origin_y + object.tile_y * tile_pixels + extent.top, extent.width, extent.height};
			if (!faded && !rects_overlap(art, m_bubble_grown))
			{
				continue;
			}
			// the sprite pass's anchor (the shake included) and frame
			const int anchor_x =
				origin_x + object.tile_x * tile_pixels - object_anchor_offset + object_shake_offset_px(object);
			const int anchor_y = origin_y + object.tile_y * tile_pixels - object_anchor_offset;
			if (object.felled && object.depleted)
			{
				// the stump a felled tree leaves draws solid under it
				const object_art_ref stump_ref = object_art_of(object.display_id, true);
				if (stump_ref.shadows != nullptr)
				{
					stump_ref.shadows->draw_silhouette(target, stump_ref.sheet, stump_ref.frame, anchor_x, anchor_y,
					                                   color{channel_off, channel_off, channel_off, opaque_alpha});
				}
			}
			const object_art_ref art_ref = object_art_of(object.display_id, object.is_stump());
			if (art_ref.shadows == nullptr)
			{
				continue;
			}
			// at its own fade (a depleting node), so a half-gone solid node clears only its share
			const std::uint8_t red = faded ? opaque_alpha : channel_off;
			art_ref.shadows->draw_silhouette(target, art_ref.sheet,
			                                 object_frame_now(object, art_ref, m_ambient_life_seconds + extra_seconds),
			                                 anchor_x, anchor_y, color{red, channel_off, channel_off, object_alpha(object)});
		}
		// B: a body, item or ground-layer object drawn before faded art and shown through it keeps the revealed grass off
		// it too. The ground-layer objects are few and flat, so they go in uncut
		stamp_ground_layer_objects(target, extra_seconds, other_thing);
		for (const draw_item& item : m_draw_items)
		{
			if (item.ground != nullptr)
			{
				stamp_ground_item(target, *item.ground, other_thing);
			}
			else if (!item.shadow_only && !is_effect_art(item) && item.object == nullptr && item.entity != &m_player)
			{
				mask_body(target, item, extra_seconds, other_thing, tint_blend::additive);
			}
		}
		mask_body(target, m_draw_items[m_bubble_player_item], extra_seconds, player_body, tint_blend::additive);
		target.end_player_mask();
	}

	void in_game_screen::mask_body(renderer& target, const draw_item& item, double extra_seconds, const color& tint,
	                               tint_blend blend)
	{
		// the body's box over every frame, grown by a tile for gear past it (a weapon's reach) and by the ripple's shift
		constexpr int gear_reach_px = tile_pixels;
		const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
		const int screen_x = m_camera.to_screen_x(center.x);
		const int screen_y = m_camera.to_screen_y(center.y);
		const entity_hitmask::silhouette_box box = m_hitmask.body_bounds(*item.entity, !item.is_creature);
		if (box.valid)
		{
			const int reach = gear_reach_px + static_cast<int>(std::ceil(item.status_veil_ripple.pixels));
			const rect drawn{screen_x + box.left - reach, screen_y + box.top - reach, box.right - box.left + 2 * reach,
			                 box.bottom - box.top + 2 * reach};
			if (!rects_overlap(drawn, m_bubble_grown))
			{
				return;
			}
		}
		// at the body's drawn alpha and through its ripple bands, as the sprite pass draws it. The walk-behind cut is left
		// out on purpose: where a nearer column cuts the body, that column's own art follows in the list and writes R
		entity_renderer& compositor = item.is_creature ? m_context.creatures : m_context.entities;
		const color drawn_tint{tint.r, tint.g, tint.b,
		                       static_cast<std::uint8_t>((static_cast<int>(tint.a) * entity_body_alpha(item)) / opaque_alpha)};
		const std::span<const equipped_visual> worn = worn_of(item);
		draw_entity_rippled(target, item, screen_x, screen_y, extra_seconds, [&](const int body_x)
		{
			compositor.draw_silhouette(*item.entity, worn, body_x, screen_y, drawn_tint, blend);
		});
	}

	int in_game_screen::depth_view_tile_y() const
	{
		return static_cast<int>(std::floor(m_camera.to_world_y(0) / tile_pixels));
	}
} // namespace hb::client
