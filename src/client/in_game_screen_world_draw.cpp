#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "angles.h"
#include "content_cache.h" // item_sets - the worn-set visual
#include "entity_renderer.h"
#include "fireflies.h"
#include "graphics_settings.h"
#include "item_art.h"
#include "item_catalog.h"
#include "object_animations.h"
#include "object_art.h"
#include "object_tint.h"
#include "renderer.h"
#include "sprite.h"
#include "ui_colors.h"  // element_color - the palette a spell's damage number is tinted from

#include "shared/game/tile_geometry.h"
#include "shared/util/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <vector>

// The in-game screen's world drawing: the map, trees and fireflies, draw items, sprites, worn gear, teleport smoke.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

	std::uint8_t in_game_screen::corpse_alpha_of(double fade_elapsed)
	{
		if (fade_elapsed < 0.0)
		{
			return entity_opaque_alpha;
		}
		return static_cast<std::uint8_t>(std::lround(
			(1.0 - std::clamp(fade_elapsed / corpse_fade_seconds, 0.0, 1.0)) * entity_opaque_alpha));
	}

	int in_game_screen::animation_frame_offset(const object_animations::animation& anim, double time,
	                                           double phase) const
	{
		// position = time * rate + start, in frames; the start is scrambled on its own multiplier so adjacent
		// objects start well apart, and a cycle is one run of frame_count frames
		const double rate = object_animations::rate_of(anim, phase);
		const double start = phase * anim.start_frames_per_phase;
		const double count = static_cast<double>(anim.frame_count);
		const double position = time * rate + start;
		if (!anim.follows_tree_sway)
		{
			return object_animations::frame_at(anim, position);
		}
		const bool sway = m_tree_sway_seen_valid ? m_tree_sway_seen : m_context.graphics.tree_sway;
		// A tree shows its natural frame or rests on frame 1, and only switches where the two agree: an OFF lets
		// it run until its cycle wraps (or rest at once if it is on frame 1), an ON holds it on frame 1 until its
		// cycle comes round. Replayed over the remembered toggles, so a toggle mid-settle stays smooth too.
		bool natural = sway;
		const std::size_t toggles = m_tree_sway_toggle_count;
		if (toggles > 0 && time - m_tree_sway_toggles[toggles - 1] < object_animations::sway_settle_seconds())
		{
			// what toggle i set: the newest set the current state, each older one the opposite of the next
			const auto set_by = [&](std::size_t i)
			{
				return (toggles - 1 - i) % tree_sway_toggle_states == 0 ? sway : !sway;
			};
			natural = !set_by(0); // settled before the oldest remembered toggle
			for (std::size_t i = 0; i < toggles; ++i)
			{
				const double at_toggle = m_tree_sway_toggles[i] * rate + start;
				const double until = i + 1 < toggles ? m_tree_sway_toggles[i + 1] * rate + start : position;
				const bool on_first_frame = object_animations::frame_at(anim, at_toggle) == 0;
				const bool wrapped = std::floor(until / count) > std::floor(at_toggle / count);
				natural = set_by(i) ? (natural || on_first_frame || wrapped) : (natural && !on_first_frame && !wrapped);
			}
		}
		return natural ? object_animations::frame_at(anim, position) : 0;
	}

	void in_game_screen::note_tree_sway_setting()
	{
		const bool sway = m_context.graphics.tree_sway;
		if (!m_tree_sway_seen_valid)
		{
			m_tree_sway_seen = sway; // the screen opens settled on the setting
			m_tree_sway_seen_valid = true;
			return;
		}
		// every remembered toggle has settled: forget them, so the draw takes the plain path
		if (m_tree_sway_toggle_count > 0
		    && m_ambient_life_seconds - m_tree_sway_toggles[m_tree_sway_toggle_count - 1] >= object_animations::sway_settle_seconds())
		{
			m_tree_sway_toggle_count = 0;
		}
		if (sway == m_tree_sway_seen)
		{
			return;
		}
		m_tree_sway_seen = sway;
		if (m_tree_sway_toggle_count == m_tree_sway_toggles.size())
		{
			// the oldest falls out: tree_sway_toggle_memory toggles inside one settle window cannot be mashed
			std::shift_left(m_tree_sway_toggles.begin(), m_tree_sway_toggles.end(), 1);
			--m_tree_sway_toggle_count;
		}
		m_tree_sway_toggles[m_tree_sway_toggle_count] = m_ambient_life_seconds;
		++m_tree_sway_toggle_count;
	}

	double in_game_screen::tree_phase_of(int tile_x, int tile_y)
	{
		return tile_x * tree_phase_per_tile_x + tile_y * tree_phase_per_tile_y;
	}

	std::size_t in_game_screen::object_frame_now(const map_object& object, const object_art_ref& ref,
	                                             double time) const
	{
		if (ref.animation == nullptr)
		{
			return ref.frame;
		}
		const int offset = animation_frame_offset(*ref.animation, time, tree_phase_of(object.tile_x, object.tile_y));
		return ref.frame + static_cast<std::size_t>(offset);
	}

	in_game_screen::object_art_ref in_game_screen::object_art_of(std::uint16_t display_id, bool stump) const
	{
		const object_animations::animation* anim = object_animations::find(display_id);
		const std::size_t cycle = anim != nullptr ? static_cast<std::size_t>(anim->frame_count) : 1;
		const object_art::entry* own = object_art::find(display_id);
		if (stump)
		{
			// HB-0750: the felled tree's own stump sheet; a type without one is an empty sprite, which draws nothing
			const std::size_t stump_sheet =
				own != nullptr ? object_art::slot_of(*own) + object_art::stump_slot_offset : 0;
			sprite* stump_art = own != nullptr ? m_context.dynamic_sprites.find(stump_sheet) : nullptr;
			if (stump_art != nullptr && stump_art->get_frame_count() > 0 && m_context.dynamic_shadows.is_loaded())
			{
				return object_art_ref{stump_art, &m_context.dynamic_shadows, stump_sheet, 0, nullptr};
			}
			// no shadow caster either: a stump-less felled tree casts nothing (the shadow passes skip a null caster)
			return object_art_ref{&sprite_collection::empty_sprite(), nullptr, stump_sheet, 0, nullptr};
		}
		if (own != nullptr)
		{
			const std::size_t sheet = object_art::slot_of(*own);
			sprite* own_art = m_context.dynamic_sprites.find(sheet);
			if (own_art != nullptr && own_art->get_frame_count() >= own->first_frame + cycle &&
			    m_context.dynamic_shadows.is_loaded())
			{
				return object_art_ref{own_art, &m_context.dynamic_shadows, sheet, own->first_frame, anim};
			}
			// a missing or short own sheet (the load warned): the object falls back to its stride cell
		}
		const game::object_sheet_cell cell = game::object_sheet_cell_of(display_id);
		sprite& sheet_art = m_context.object_sprites[cell.sprite];
		// the cells after a listed id's are other objects, and a short object sheet's: the first cell stands still
		const bool cycles = anim != nullptr && own == nullptr && sheet_art.get_frame_count() >= cell.frame + cycle;
		return object_art_ref{&sheet_art, &m_context.object_shadows, cell.sprite, cell.frame, cycles ? anim : nullptr};
	}

	sprite* in_game_screen::object_tinted_art(const map_object& object) const
	{
		const hb::shared::net::gameobject_interaction_cache_row* row =
			m_context.content.gameobject_interaction_of(object.gameobject_id);
		if (object.is_stump() || row == nullptr || row->color_id == 0)
		{
			return nullptr;
		}
		const object_art_ref ref = object_art_of(object.display_id);
		// the mask sheet sits beside an own sheet; a stride-cell object recolours whole
		const sprite* masks = ref.shadows == &m_context.dynamic_shadows
			? m_context.dynamic_sprites.find(ref.sheet + object_art::mask_slot_offset)
			: nullptr;
		return object_tint::tinted_art(m_context.target, *ref.art, ref.frame, masks, row->color_id);
	}

#ifdef DEF_CLAUDE_TESTING
	void in_game_screen::check_object_animations(sprite_collection& object_sprites, sprite_collection& dynamic_sprites)
	{
		for (const object_animations::animation& anim : object_animations::all())
		{
			const object_art::entry* own = object_art::find(anim.display_id);
			const game::object_sheet_cell cell = game::object_sheet_cell_of(anim.display_id);
			sprite* art = own != nullptr ? dynamic_sprites.find(object_art::slot_of(*own))
			                             : object_sprites.find(cell.sprite);
			if (art == nullptr)
			{
				if (own == nullptr)
				{
					hb::log::warning("animated object {}: no object sheet {}", anim.display_id, cell.sprite);
				}
				continue; // a missing own sheet: the load already warned
			}
			const std::size_t first_frame = own != nullptr ? own->first_frame : cell.frame;
			if (first_frame + static_cast<std::size_t>(anim.frame_count) > art->get_frame_count())
			{
				hb::log::warning("animated object {}: frames {}.. are past its sheet", anim.display_id, first_frame);
				continue;
			}
			if (!object_animations::is_tree(anim.display_id) || own == nullptr)
			{
				continue;
			}
			if (dynamic_sprites.find(object_art::slot_of(*own) + object_art::stump_slot_offset) == nullptr)
			{
				hb::log::warning("animated tree {}: no stump sheet (it leaves nothing when felled)", anim.display_id);
			}
			// a wind tree: each wind frame has its static object frame's size and pivot
			sprite* static_art = object_sprites.find(cell.sprite);
			if (static_art == nullptr || static_art->get_frame_count() <= cell.frame)
			{
				hb::log::warning("animated tree {}: no static object frame {}/{}", anim.display_id, cell.sprite,
				                 cell.frame);
				continue;
			}
			const hb::shared::sprite_sheet::sprite_frame expected = static_art->get_frame(cell.frame);
			for (int offset = 0; offset < anim.frame_count; ++offset)
			{
				const std::size_t index = first_frame + static_cast<std::size_t>(offset);
				if (index >= art->get_frame_count())
				{
					hb::log::warning("animated tree {}: wind frame {} is past the trees sheet", anim.display_id, index);
					break;
				}
				const hb::shared::sprite_sheet::sprite_frame wind = art->get_frame(index);
				if (wind.width != expected.width || wind.height != expected.height || wind.pivot_x != expected.pivot_x
				    || wind.pivot_y != expected.pivot_y)
				{
					hb::log::warning("animated tree {}: wind frame {} is {}x{} pivot ({},{}), static is {}x{} "
					                 "pivot ({},{})",
					                 anim.display_id, index, wind.width, wind.height, wind.pivot_x, wind.pivot_y,
					                 expected.width, expected.height, expected.pivot_x, expected.pivot_y);
				}
			}
		}
	}
#endif

	double in_game_screen::band_sway_offset(const band_sway& shape, double art_y, double frame_height, double time,
	                                        double phase)
	{
		const double height_fraction =
			frame_height > 0.0 ? std::clamp(1.0 - art_y / frame_height, 0.0, 1.0) : 0.0;
		const double amplitude = shape.max_pixels * std::pow(height_fraction, shape.pin_exponent);
		// the phase THIS band sits at: the art's own, less how far up the art the wave has had to travel to reach
		// it - subtracted, so the crest CLIMBS as time runs. waves 0 leaves exactly the one phase a tree has.
		const double band_phase = phase - two_pi * shape.waves * height_fraction;
		const double wave_time = time * shape.speed;
		const double wave = band_wave_weight_a * std::sin(wave_time * band_wave_speed_a + band_phase)
		    + band_wave_weight_b * std::sin(wave_time * band_wave_speed_b + band_phase * band_wave_phase_ratio_b);
		return amplitude * wave;
	}

	std::uint32_t in_game_screen::pack_tile(int x, int y)
	{
		return (static_cast<std::uint32_t>(x) << tile_key_y_bits) | (static_cast<std::uint32_t>(y) & tile_key_y_mask);
	}

	std::size_t in_game_screen::draw_map(renderer& target)
	{
		// The ground disc is centred on the player; during a teleport glide the view is elsewhere, so it follows the camera.
		int player_x = m_player.tile_x();
		int player_y = m_player.tile_y();
		if (m_camera.is_sliding())
		{
			player_x = static_cast<int>(std::floor(m_camera.center_x() / tile_pixels));
			player_y = static_cast<int>(std::floor(m_camera.center_y() / tile_pixels));
		}
		// A tile's screen position comes from the camera's single integer shift, so scrolling stays seamless.
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		const int radius_squared = m_render_radius_tiles * m_render_radius_tiles;

		std::size_t drawn = 0;
		for (int tile_y = player_y - m_render_radius_tiles; tile_y <= player_y + m_render_radius_tiles; ++tile_y)
		{
			for (int tile_x = player_x - m_render_radius_tiles; tile_x <= player_x + m_render_radius_tiles; ++tile_x)
			{
				const int offset_x = tile_x - player_x;
				const int offset_y = tile_y - player_y;
				if (offset_x * offset_x + offset_y * offset_y > radius_squared)
				{
					continue; // outside the circular radius
				}
				if (!m_map.in_bounds(tile_x, tile_y))
				{
					continue; // past the edge of the world
				}
				const std::uint16_t id = m_map.tile_id[m_map.index(tile_x, tile_y)];
				if (id == hb::shared::game::tile_id_none)
				{
					continue; // no ground tile here
				}
				m_tiles.draw(target, id, origin_x + tile_x * tile_pixels, origin_y + tile_y * tile_pixels);
				++drawn;
			}
		}
		return drawn;
	}

	float in_game_screen::step_and_draw_fish(renderer& target, bool water_shown, double frame_seconds)
	{
		// the fish ride the water pass: no pass, nothing to keep them off rocks or out from under front objects.
		// no fish in dungeons (user, 2026-10-22): map_environments.json's dungeon_maps
		if (!m_context.graphics.ambient_fish || !target.water_available() || map_environment::is_dungeon(m_map_light))
		{
			if (m_fish.has_fish())
			{
				m_fish.clear();
			}
			return no_fish_gain;
		}
		m_fish.load(target, m_context.archives);
		if (!m_fish.ready())
		{
			return no_fish_gain; // no sheet loaded (logged once): nothing steps, the layer is never opened
		}
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		const rect view{-origin_x, -origin_y, m_camera.view_width(), m_camera.view_height()};
		// they live out to the world's render distance (user, 2026-10-22), so they fade up before they show
		constexpr float half = 0.5f; // the view's centre
		water_fish::living_area area{};
		area.centre_x = static_cast<float>(view.x) + static_cast<float>(view.width) * half;
		area.centre_y = static_cast<float>(view.y) + static_cast<float>(view.height) * half;
		area.radius = static_cast<float>(m_render_radius_tiles * tile_pixels);
		area.view = view;
		m_fish.update(m_water, area, frame_seconds);
		// the layer is cleared and bound only when a fish reaches into the view
		if (!water_shown || !m_fish.any_in_view(view) || !target.begin_water_fish())
		{
			return no_fish_gain;
		}
		const bool drew = m_fish.draw(target, origin_x, origin_y, view);
		target.end_water_fish();
		return drew ? full_fish_gain : no_fish_gain;
	}

	void in_game_screen::draw_firefly(renderer& target, float art_left, float art_top, double tree_phase,
	                                  int bug, double time, const hb::shared::sprite_sheet::sprite_frame& frame,
	                                  const fireflies::spot& head)
	{
		// the bug's look blends between its day form (a faint dark mote) and its night form (the warm
		// green-gold ember) on the same curve as the rest of the night lighting
		const double night = 1.0 - m_light.time_strength();
		const auto blend = [&](std::uint8_t day_channel, std::uint8_t night_channel)
		{
			return static_cast<std::uint8_t>(
				std::lround(day_channel + (night_channel - day_channel) * night));
		};
		const color body{blend(firefly_day_color.r, firefly_night_color.r),
		                 blend(firefly_day_color.g, firefly_night_color.g),
		                 blend(firefly_day_color.b, firefly_night_color.b),
		                 blend(firefly_day_color.a, firefly_night_color.a)};
		// the trail first (dimmer, 1px), sampled back along the bug's own path - stateless re-evaluation
		for (int sample = firefly_trail_samples; sample >= 1; --sample)
		{
			const fireflies::spot past = fireflies::evaluate(
				tree_phase, bug, time - sample * firefly_trail_step_seconds, frame.width, frame.height);
			float fade = 1.0f;
			for (int step = 0; step < sample; ++step)
			{
				fade *= firefly_trail_falloff;
			}
			target.fill_rect(rect{static_cast<int>(std::lround(art_left + past.x)),
			                      static_cast<int>(std::lround(art_top + past.y)), firefly_trail_pixels,
			                      firefly_trail_pixels},
			                 color{body.r, body.g, body.b,
			                       static_cast<std::uint8_t>(body.a * fade * head.brightness)});
		}
		// then the head, its alpha breathing with the blink
		target.fill_rect(rect{static_cast<int>(std::lround(art_left + head.x)),
		                      static_cast<int>(std::lround(art_top + head.y)), firefly_head_pixels,
		                      firefly_head_pixels},
		                 color{body.r, body.g, body.b,
		                       static_cast<std::uint8_t>(body.a * head.brightness)});
	}

	void in_game_screen::prepare_player_bodies(double extra_seconds)
	{
		m_model_bodies.clear();
		// the nearby lights shade only a 3D body (a sprite's shading is in its art)
		const bool shaded = m_context.entities.wants_output_composite();
		for (const draw_item& item : m_draw_items)
		{
			// a shadow-only item's body is off-view: its shadow stays on the sprite data
			if (item.entity != nullptr && !item.is_creature && !item.shadow_only)
			{
				// where the sprite pass will draw it, so the 3D walk advances by the ground it really covers
				const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
				entity_renderer::prepared_body& body =
					m_model_bodies.emplace_back(entity_renderer::prepared_body{item.entity, center.x, center.y});
				body.worn = worn_of(item);
				if (shaded)
				{
					body.lights = body_lights_at(center.x, center.y);
				}
			}
		}
		m_context.entities.prepare_frame(m_model_bodies, m_output_bodies);
	}

	void in_game_screen::build_draw_items(double extra_seconds)
	{
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		const bool shadows_on = m_context.graphics.shadow != shadow_mode::off;
#ifdef DEF_CLAUDE_TESTING
		adopt_object_shadow_edits();
#endif

		// draw_item and its sort rule live in the header, shared by the shadow and sprite passes.
		constexpr int streak_draw_tie = air_draw_tie; // a streak draws after the object/entity on its tile
		std::vector<draw_item>& items = m_draw_items;
		items.clear(); // keeps the capacity: the steady state allocates nothing
		items.reserve(m_map_objects.size() + m_remote_entities.size() + 1 + 2 * m_pets.size());

		for (const auto& entry : m_map_objects)
		{
			const map_object& object = entry.second;
			if (object_draw_layers::is_ground(object.display_id))
			{
				continue; // HB-0803: drawn in the ground pass, and casts no shadow
			}
			// HB-0340: by the art rect, not the anchor, so a building whose anchor is off-view still draws
			const object_art_extent extent = object_art_extent_of(object.display_id, object.is_stump());
			const rect art{origin_x + object.tile_x * tile_pixels + extent.left,
			               origin_y + object.tile_y * tile_pixels + extent.top, extent.width, extent.height};
			const bool art_in_view = reaches_view(art, object_cull_margin_pixels);
			// a shadow can fall into view from art that is not: kept for the shadow passes alone
			if (!art_in_view
			    && (!shadows_on || extent.shadow_reach <= 0
			        || !reaches_view(art, object_cull_margin_pixels + extent.shadow_reach)))
			{
				continue;
			}
			items.push_back({live_draw_band, object.tile_y, object.tile_x, 0, &object, nullptr});
			items.back().shadow_only = !art_in_view;
			const object_depth_columns& columns = depth_columns_of(object);
			if (art_in_view && columns.large)
			{
				items.back().depth_columns = &columns;
			}
		}
		// Illusion's appearance swap (legacy world 0106 `masks_identity`) is a viewer property, resolved once per frame.
		const bool mask_identity = illusion_masks_identity();
		std::size_t disguise_slot = 0;
		for (const auto& remote : m_remote_entities)
		{
			const game::entity& other = *remote.second.sim;
			// A corpse joins the band under everything; `dead` is the marker, set on every arrival path.
			items.push_back({remote.second.dead ? corpse_draw_band : live_draw_band, other.tile_y(),
			                 other.tile_x(), 1, nullptr, &other, remote.second.is_creature,
			                 remote.second.fade_elapsed});
			// The status tint rides the body's own renderable; update() already advanced both fades.
			resolve_status_body(items.back(), remote.second.status_fade, remote.second.status_veil_fade);
			// Every other PLAYER wears your face (1999: owner type < 10); corpses are disguised too.
			if (mask_identity && !remote.second.is_creature)
			{
				items.back().entity =
					disguised_body(static_cast<const game::player&>(other), disguise_slot);
				items.back().disguised = true;
				++disguise_slot;
			}
		}
		// the local body follows the same rule - m_player_dead is its own dead marker (mark_local_player_dead
		// sets it; the revive warp clears it)
		items.push_back({m_player_dead ? corpse_draw_band : live_draw_band, m_player.tile_y(),
		                 m_player.tile_x(), 1, nullptr, &m_player});
		resolve_status_body(items.back(), m_player_status_fade, m_player_status_veil_fade);
		// pets float beside their owners: two parts each, either side of the owner on its tile (HB-0437)
		push_pet_draws(extra_seconds, items);
		// Status auras get their own renderable and tie: ground under the feet, overhead in the air.
		m_status_auras.clear();
		m_context.entities.clear_worn_glow_lights(); // HB-0870: this frame's lit worn pieces queue as they draw
		m_status_statics.clear();
		m_puffs.begin_frame();
		for (const auto& remote : m_remote_entities)
		{
			if (remote.second.sim == nullptr)
			{
				continue;
			}
			// HOW MUCH OF THE BODY IS THERE for its rings and sparks (spells.md 4.79): the veil's alpha, exactly as the
			// veil scales the body's treatment, times a retired corpse's fade
			const std::uint8_t fade_alpha = static_cast<std::uint8_t>(
				(static_cast<int>(status_body_alpha_of(remote.second.status_veil_fade)) *
				 static_cast<int>(corpse_alpha_of(remote.second.fade_elapsed))) /
				static_cast<int>(entity_opaque_alpha));
			push_status_auras(*remote.second.sim, !remote.second.is_creature, remote.second.statuses,
			                  remote.second.dead ? corpse_draw_band : live_draw_band, fade_alpha, extra_seconds, items);
			push_ability_aura(*remote.second.sim, remote.second.ability_aura, remote.second.ability_aura_since,
			                  remote.second.dead ? corpse_draw_band : live_draw_band, fade_alpha, items);
		}
		push_ability_aura(m_player, m_player_ability_aura, m_player_ability_aura_since,
		                  m_player_dead ? corpse_draw_band : live_draw_band,
		                  status_body_alpha_of(m_player_status_veil_fade), items);
		push_status_auras(m_player, true, m_player_statuses, m_player_dead ? corpse_draw_band : live_draw_band,
		                  status_body_alpha_of(m_player_status_veil_fade), extra_seconds, items);
		m_puffs.end_frame();
		// Every puff left behind, by the tile it was left on - after its host has gone, too.
		for (std::size_t p = 0; p < m_puffs.size(); ++p)
		{
			const puff& left = m_puffs.at(p);
			if (left.spec.layer == puff_trail_spec::layer_mode::over)
			{
				continue; // drawn after the sorted world, over every body (draw_world_sprites)
			}
			draw_item d;
			d.tile_y = left.tile_y;
			d.tile_x = left.tile_x;
			d.tie = left.spec.layer == puff_trail_spec::layer_mode::air ? air_draw_tie : ground_draw_tie;
			d.puff_index = static_cast<int>(p);
			items.push_back(d);
		}
		// ground items: only the TOP (highest z) item per tile is drawn; the rest are buried under it. tie 0
		// (like a ground decal) so an entity (tie 1) on the same tile stands in front of it.
		std::unordered_map<std::uint32_t, const ground_item*> ground_tops; // packed (x<<16|y) -> top item
		for (const auto& entry : m_ground_items)
		{
			const ground_item& gi = entry.second;
			// HB-0340: by its tile against the view, as the objects cull by their art
			const rect cell{origin_x + gi.tile_x * tile_pixels, origin_y + gi.tile_y * tile_pixels, tile_pixels,
			                tile_pixels};
			if (!reaches_view(cell, ground_item_cull_margin_pixels))
			{
				continue;
			}
			const std::uint32_t key = pack_tile(gi.tile_x, gi.tile_y);
			const auto found = ground_tops.find(key);
			if (found == ground_tops.end() || gi.z > found->second->z)
			{
				ground_tops[key] = &gi;
			}
		}
		for (const auto& [key, gi] : ground_tops)
		{
			draw_item d;
			d.tile_y = gi->tile_y;
			d.tile_x = gi->tile_x;
			d.tie = ground_draw_tie;
			d.ground = gi;
			items.push_back(d);
		}
		// Rain streaks sort by the tile they land on; ground splashes were already drawn under everything.
		const std::size_t streak_count = m_weather.falling_streak_count();
		for (std::size_t s = 0; s < streak_count; ++s)
		{
			float impact_world_x = 0.0f;
			float impact_world_y = 0.0f;
			if (!m_weather.falling_streak_impact(s, impact_world_x, impact_world_y))
			{
				continue;
			}
			draw_item d;
			d.tile_y = static_cast<int>(std::floor(impact_world_y / tile_pixels));
			d.tile_x = static_cast<int>(std::floor(impact_world_x / tile_pixels));
			d.tie = streak_draw_tie;
			d.streak_index = static_cast<int>(s);
			items.push_back(d);
		}
		// Effects and spell layers join the sorted pass by the tile under their world point.
		for (std::size_t e = 0; e < m_effects.world_sprite_count(); ++e)
		{
			double world_x = 0.0;
			double world_y = 0.0;
			m_effects.world_sprite_anchor(e, world_x, world_y);
			draw_item d;
			d.tile_y = static_cast<int>(std::floor(world_y / tile_pixels));
			d.tile_x = static_cast<int>(std::floor(world_x / tile_pixels));
			// a ground-level instance sorts with the decals (tie 0) so the entity standing on the tile draws
			// IN FRONT of it - an effect at a caster's own feet must not cover the caster
			d.tie = m_effects.world_sprite_ground_level(e) ? ground_draw_tie : air_draw_tie;
			d.effect_index = static_cast<int>(e);
			items.push_back(d);
		}
		m_waiting_spell_casters.clear();
		for (std::size_t s = 0; s < m_spells.world_sprite_count(); ++s)
		{
			// HB-0884: a layer still waiting out its start_delay draws nothing, so it joins no sort; its shadow claim is
			// kept (below), since a claimed lamp takes the merge path whether or not the caster draws
			if (!m_spells.world_sprite_started(s))
			{
				if (shadows_on && m_spells.world_sprite_casts_shadow(s))
				{
					m_waiting_spell_casters.push_back(s);
				}
				continue;
			}
			double world_x = 0.0;
			double world_y = 0.0;
			m_spells.world_sprite_anchor(s, world_x, world_y);
			draw_item d;
			d.tile_y = static_cast<int>(std::floor(world_y / tile_pixels));
			d.tile_x = static_cast<int>(std::floor(world_x / tile_pixels));
			d.tie = air_draw_tie;
			d.spell_index = static_cast<int>(s);
			d.layer_order = m_spells.world_sprite_order(s);
			items.push_back(d);
		}
		// Arrows in flight (HB-0375) sort by the ground tile under them, which moves with the arrow.
		for (std::size_t a = 0; a < m_arrow_shots.size(); ++a)
		{
			const arrow_shot& shot = m_arrow_shots[a];
			if (!shot.released || shot.flight_seconds <= 0.0)
			{
				continue; // still drawing the bow, or nothing to draw
			}
			const world_point ground = arrow_position(shot).ground;
			draw_item d;
			d.tile_y = static_cast<int>(std::floor(ground.y / tile_pixels));
			d.tile_x = static_cast<int>(std::floor(ground.x / tile_pixels));
			d.tie = air_draw_tie;
			d.arrow_index = static_cast<int>(a);
			items.push_back(d);
		}

		raise_over_large_objects(items);
		// layer_order keeps co-located spell layers in authored order; draw_band outranks the row (corpses behind).
		std::ranges::stable_sort(items, [](const draw_item& a, const draw_item& b)
		{
			if (a.draw_band != b.draw_band)
				return a.draw_band < b.draw_band;
			if (a.tile_y != b.tile_y)
				return a.tile_y < b.tile_y;
			if (a.tile_x != b.tile_x)
				return a.tile_x < b.tile_x;
			if (a.tie != b.tie)
				return a.tie < b.tie;
			return a.layer_order < b.layer_order;
		});
		// the large objects, in the order they will stamp and draw
		collect_walk_behind_occluders();

		// Resolve each player's worn gear once for all three passes; the pool reuses its vectors.
		std::size_t worn_slot = 0;
		for (draw_item& item : items)
		{
			if (item.entity == nullptr || item.is_creature)
			{
				continue; // only a player wears anything separable from its own art
			}
			const std::vector<panel_item>* equipped = nullptr;
			// The disguise branch first: a stand-in keeps the real id, so the lookup would return their real gear.
			if (item.disguised || item.entity == &m_player)
			{
				equipped = &m_equipped_items;
			}
			else if (const auto found = m_remote_entities.find(item.entity->id());
			         found != m_remote_entities.end())
			{
				equipped = &found->second.worn;
			}
			if (equipped == nullptr || equipped->empty())
			{
				continue;
			}
			if (worn_slot >= m_worn_pool.size())
			{
				m_worn_pool.emplace_back();
			}
			m_worn_pool[worn_slot] = build_worn(*equipped);
			if (m_worn_pool[worn_slot].empty())
			{
				continue; // every piece resolved to no model - leave worn_index at -1 and reuse the slot
			}
			item.worn_index = static_cast<int>(worn_slot);
			++worn_slot;
		}

		// Resolve each caster's shadow once here; the shadow pass runs once per light source.
		if (m_context.graphics.shadow != shadow_mode::off)
		{
			for (draw_item& item : items)
			{
				double caster_x = 0.0;
				double caster_y = 0.0;
				if (!caster_world_point(item, extra_seconds, caster_x, caster_y))
				{
					continue; // casts nothing - shadow_cast keeps its zero strength
				}
				const shadow_claim claim = shadow_claim_at(caster_x, caster_y);
				item.shadow_source = claim.source;
				item.shadow_cast = claim.projection;
				// a map object's authored knobs reshape the light's projection; the direction stays the light's
				const object_shadows::caster* knobs =
					item.object != nullptr ? object_shadows::find(item.object->display_id) : nullptr;
				if (knobs != nullptr)
				{
					item.shadow_cast = object_shadows::shaped(*knobs, claim.projection);
				}
			}
		}
		// HB-0884: which lights claim a caster, so a lamp asks one flag instead of scanning every item
		m_light_has_casters.assign(m_lights.emitters().size(), 0);
		const auto claim_light = [this](int source, const shadow_projection& cast)
		{
			if (source >= 0 && cast.strength > 0.0f && static_cast<std::size_t>(source) < m_light_has_casters.size())
			{
				m_light_has_casters[static_cast<std::size_t>(source)] = 1;
			}
		};
		for (const draw_item& item : items)
		{
			claim_light(item.shadow_source, item.shadow_cast);
		}
		for (const std::size_t waiting : m_waiting_spell_casters)
		{
			double caster_x = 0.0;
			double caster_y = 0.0;
			m_spells.world_sprite_anchor(waiting, caster_x, caster_y);
			const shadow_claim claim = shadow_claim_at(caster_x, caster_y);
			claim_light(claim.source, claim.projection);
		}
	}

	// The world itself, in depth order. It no longer draws over a shadow field - the shadows are in the light
	// buffer now - so this pass is purely the sprites.
	void in_game_screen::draw_world_sprites(renderer& target, double extra_seconds)
	{
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		// the click-to-use object under the pointer draws brighter (ui_colors::object_hover_brighten)
		const map_object* hovered_object = nullptr;
		if (const auto found = m_map_objects.find(hovered_object_id()); found != m_map_objects.end())
		{
			hovered_object = &found->second;
		}
		const int view_tile_y = depth_view_tile_y();
		for (const draw_item& item : m_draw_items)
		{
			if (item.shadow_only)
			{
				continue; // in the list for its shadow alone; its art is off-view
			}
			if (is_effect_art(item))
			{
				if (!m_effects_after_grass)
				{
					draw_effect_art(target, item, extra_seconds);
				}
			}
			else if (item.ground != nullptr)
			{
				// an item lying on the tile: its ground icon (the item_atlases "ground" sheet), faded for non-owners during
				// the owner-protection window. Anchored at the tile pixel; the frame's own pivot positions it.
				const ground_item& gi = *item.ground;
				const item_catalog::item_display* disp = item_catalog::get(gi.display_id);
				const item_catalog::gendered_view* view = disp != nullptr ? disp->view_for(0) : nullptr;
				if (view != nullptr && view->ground_frame >= 0)
				{
					// the icon, or its recolor when the item has a tint (HB-0441)
					const item_art::frame_ref art = item_art::resolve(
						target, m_context.item_atlases, item_catalog::ground_atlas_sprite, gi.display_id,
						view->ground_frame, item_art::color_of_piece(m_context.content, static_cast<int>(gi.item_id), gi.color_id));
					sprite& ground_icons = *art.art;
					const std::size_t frame = art.frame;
					// centre the icon's content on the tile's centre. sprite::draw places the frame top-left at
					// (anchor + pivot), so back the pivot and half the logical size out of the tile centre.
					const hb::shared::sprite_sheet::sprite_frame f = ground_icons.get_frame(frame);
					const int tile_cx = origin_x + gi.tile_x * tile_pixels + tile_pixels / 2;
					const int tile_cy = origin_y + gi.tile_y * tile_pixels + tile_pixels / 2;
					const int anchor_x = tile_cx - f.pivot_x - f.logical_width() / 2;
					const int anchor_y = tile_cy - f.pivot_y - f.logical_height() / 2;
					const std::uint8_t alpha = ground_item_alpha(gi);
					if (alpha >= opaque_alpha)
					{
						ground_icons.draw(target, frame, anchor_x, anchor_y);
					}
					else
					{
						ground_icons.draw_tinted(target, frame, anchor_x, anchor_y,
						                         color{untinted_color.r, untinted_color.g, untinted_color.b, alpha});
					}
				}
			}
			else if (item.object != nullptr)
			{
				// a wind tree draws from the trees sheet, anything else from its object frame (object_art_of)
				const object_art_ref ref = object_art_of(item.object->display_id, item.object->is_stump());
				// anchor like the original (tile screen pixel); the sprite's own per-frame pivot is added in draw
				// (the object's ground shadow is already down - PASS 1 laid the whole shadow field first)
				// HB-0750: a struck tree's shake is a draw offset only (footprint and picking stay put)
				const int anchor_x = origin_x + item.object->tile_x * tile_pixels - object_anchor_offset
				                     + object_shake_offset_px(*item.object);
				const int anchor_y = origin_y + item.object->tile_y * tile_pixels - object_anchor_offset;
				// HB-0662: a tinted type (a gem rock) draws its recoloured copy, as frame 0 of its own one-frame sprite
				sprite* const tinted = object_tinted_art(*item.object);
				sprite& art = tinted != nullptr ? *tinted : *ref.art;
				const bool hovered = item.object == hovered_object;
				// HB-0645: a depleted resource node fades out; a struck one flashes like a hovered one
				const std::uint8_t alpha = object_alpha(*item.object);
				const bool flashing = item.object->hit_flash_seconds > 0.0;
				// HB-0342: the art's own draws through the bubble fade; the fireflies (untextured fills) never are
				const auto draw_faded = [&](std::size_t plain_frame_index)
				{
					const std::size_t frame_index = tinted != nullptr ? 0 : plain_frame_index;
					const bool faded = item.bubble_fade && m_bubble_amount > 0.0f && target.begin_bubble_fade();
					draw_object_frame(target, art, frame_index, anchor_x, anchor_y, alpha, hovered || flashing);
					if (faded)
					{
						++m_bubble_faded;
						target.end_bubble_fade();
						// HB-0743: the grass reveals behind exactly the art faded here (draw_player_mask)
						const auto slot = static_cast<std::size_t>(&item - m_draw_items.data());
						if (m_bubble_faded_items.empty() || m_bubble_faded_items.back() != slot)
						{
							m_bubble_faded_items.push_back(slot);
						}
					}
				};
				if (item.object->felled && item.object->depleted)
				{
					// HB-0750: a felled tree fades out over the stump it leaves (a type without stump art: nothing under)
					const object_art_ref stump_ref = object_art_of(item.object->display_id, true);
					stump_ref.art->draw(target, stump_ref.frame, anchor_x, anchor_y);
				}
				if (object_animations::is_tree(item.object->display_id) && !item.object->is_stump())
				{
					// trees live: a wind tree cycles its frames and fireflies circle the crown - the far half of
					// each orbit draws UNDER the art here, the near half OVER it below (after the grass when it waits)
					if (!m_effects_after_grass)
					{
						draw_tree_fireflies(target, item, extra_seconds, false);
					}
					draw_faded(object_frame_now(*item.object, ref, m_ambient_life_seconds + extra_seconds));
					if (!m_effects_after_grass)
					{
						draw_tree_fireflies(target, item, extra_seconds, true);
					}
				}
				else
				{
					draw_faded(object_frame_now(*item.object, ref, m_ambient_life_seconds + extra_seconds));
				}
				// HB-0355: the teleport smoke this object is level with or behind, over it, before anything nearer
				// (after the grass, against the depth stamp, when the smoke waits for it)
				if (item.occluder_index >= 0 && !m_smoke_after_grass)
				{
					draw_teleport_smoke_over(
						target, m_walk_behind_occluders[static_cast<std::size_t>(item.occluder_index)], false);
				}
			}
			else
			{
				// entity at its own interpolated position so it slides smoothly through the eased camera
				const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
				const int screen_x = m_camera.to_screen_x(center.x);
				const int screen_y = m_camera.to_screen_y(center.y);
				// Creatures composite from their entity pak, players from layered body/hair/gear; the shadow is already
				// down.
				entity_renderer& compositor = item.is_creature ? m_context.creatures : m_context.entities;
				// The Dark Knights set's smoke: the left-behind silhouettes go under the body, the shimmer over it below.
				const bool set_shadowed = wears_set_shadow(item);
				const double set_shadow_now = m_ambient_life_seconds + extra_seconds;
				if (set_shadowed)
				{
					m_set_shadow_trail.observe(item.entity->id(), item.entity->look(), item.entity->action(),
					                           item.entity->animation_frame(), worn_of(item), center.x, center.y,
					                           set_shadow_now);
				}
				// the trails under the body wait for the grass with the rest of the effect art
				if (!m_effects_after_grass)
				{
					draw_body_trails(item, set_shadow_now);
				}
				// A retired corpse fades out with its gear, through the same passes as the living body.
				const std::uint8_t corpse_alpha = corpse_alpha_of(item.fade_elapsed);
				const std::uint8_t alpha = entity_body_alpha(item);
				// the worn list was resolved once in build_draw_items - three passes read it now, and the
				// depth stamp runs before this one, so it could not be built here any more
				const std::span<const equipped_visual> worn = worn_of(item);
				// The treatment resolves before the body draws, since `composite` interleaves per layer.
				// It scales by the corpse fade and the veil (spells.md 4.76), never by its own translucency.
				const int treatment_strength =
					(static_cast<int>(corpse_alpha) * static_cast<int>(item.status_veil_alpha)) / entity_opaque_alpha;
				color tint = item.status_tint;
				tint.a = (tint.a > 0 && treatment_strength > 0)
					         ? static_cast<std::uint8_t>((static_cast<int>(tint.a) * treatment_strength) / entity_opaque_alpha)
					         : static_cast<std::uint8_t>(0);
				// the `replace` offset rides the same two fades, for the same reasons and by the same factor
				const auto fade_offset = [&](int channel)
				{
					return (channel * treatment_strength) / entity_opaque_alpha;
				};
				const int offset_r = fade_offset(item.status_offset_r);
				const int offset_g = fade_offset(item.status_offset_g);
				const int offset_b = fade_offset(item.status_offset_b);
				const bool self_composite =
					tint.a > 0 && item.status_tint_mode == status_tint_model::composite;
				// Every pass of the body at a given x, so a ripple (spells.md 4.80) can draw the composite per band.
				// HB-0870: a worn glow queues its light once per body: not for a corpse, not again for a later band
				bool glow_light_pending = item.draw_band != corpse_draw_band;
				// A 3D body draws from a cell at the window's resolution: it and every layer over it are held for the
				// output-space composite, which cuts them by the depth stamp at this row and lights them there. A
				// corpse sorts before everything, so there anything else in front of it covers it.
				const bool output_body = m_output_bodies && compositor.composites_in_output(*item.entity);
				const float body_row = static_cast<float>(depth_row_biased(center.y / tile_pixels, view_tile_y));
				const std::size_t body_index = static_cast<std::size_t>(&item - m_draw_items.data());
				// as the sprite pass's own test: only with this frame's occluder stamp, and never for a corpse
				const bool walk_exempt = item.draw_band == corpse_draw_band || !m_walk_behind_live;
				bubble_reveal walk_reveal = bubble_reveal::none;
				// what to_screen_x/y rounded away: the composite lands the body there (output px finer than world px)
				const float shift_x = static_cast<float>(center.x - std::round(center.x));
				const float shift_y = static_cast<float>(center.y - std::round(center.y));
				const auto draw_body_at = [&](const int body_x)
				{
					compositor.set_worn_glow_light_queued(glow_light_pending, screen_x - body_x);
					glow_light_pending = false;
					// held from the under-gear on: the composite draws it at the body's place in the order, which the
					// order stamp skips (a back cape drawn here would stamp nothing and sit over an earlier body)
					const bool held =
						output_body && target.begin_output_capture(body_index, body_row, walk_reveal, walk_exempt,
						                                           shift_x, shift_y);
					if (held && (m_output_held_items.empty() || m_output_held_items.back() != body_index))
					{
						m_output_held_items.push_back(body_index); // once, though a ripple draws it per band
					}
					// under-body layer (a back-facing cape) draws between the shadow and the body so the body
					// then occludes it; the rest of the gear draws over the body just below.
					if (!worn.empty())
					{
						draw_player_equipment_under(*item.entity, worn, body_x, screen_y, alpha,
						                            self_composite ? &tint : nullptr);
					}
					if (self_composite)
					{
						compositor.draw_self_composite(*item.entity, body_x, screen_y, alpha, tint);
					}
					else if (alpha == entity_opaque_alpha)
					{
						compositor.draw(*item.entity, body_x, screen_y);
					}
					else
					{
						compositor.draw_with_alpha(*item.entity, body_x, screen_y, alpha);
					}
					if (!worn.empty())
					{
						draw_player_equipment(*item.entity, worn, body_x, screen_y, alpha,
						                      self_composite ? &tint : nullptr);
					}
					// The footprint models, stamped over the finished entity. `replace` is 1999's PutSpriteRGB:
					// a subtract of the lowered channels and an add of the raised ones, clamping at both ends.
					if (item.status_tint_mode == status_tint_model::replace)
					{
						if (offset_r > 0 || offset_g > 0 || offset_b > 0)
						{
							compositor.draw_silhouette(
								*item.entity, worn, body_x, screen_y,
								color{static_cast<std::uint8_t>(std::max(0, offset_r)),
							          static_cast<std::uint8_t>(std::max(0, offset_g)),
							          static_cast<std::uint8_t>(std::max(0, offset_b)), entity_opaque_alpha},
								tint_blend::additive);
						}
						if (offset_r < 0 || offset_g < 0 || offset_b < 0)
						{
							compositor.draw_silhouette(
								*item.entity, worn, body_x, screen_y,
								color{static_cast<std::uint8_t>(std::max(0, -offset_r)),
							          static_cast<std::uint8_t>(std::max(0, -offset_g)),
							          static_cast<std::uint8_t>(std::max(0, -offset_b)), entity_opaque_alpha},
								tint_blend::subtractive);
						}
					}
					// The two flat models, kept working though no record ships them; `translucent` draws nothing here.
					else if (tint.a > 0 && !self_composite)
					{
						compositor.draw_silhouette(*item.entity, worn, body_x, screen_y, tint,
						                           item.status_tint_mode == status_tint_model::additive
						                               ? tint_blend::additive
						                               : tint_blend::alpha);
					}
					if (held)
					{
						target.end_output_capture();
					}
				};
				// HB-0341: every layer of the body below is hidden where a large object's nearer column covers it. A
				// corpse is exempt: its band draws before every object, so the art already covers it wherever it is.
				const std::size_t item_index = static_cast<std::size_t>(&item - m_draw_items.data());
				const bool walk_tested = item.draw_band != corpse_draw_band
				                         && begin_subject_walk_behind(target, center, view_tile_y, item_index, true,
				                                                      &walk_reveal);
				// HB-0342: the local player's layers measure the bubble's box (gear and overlays included)
				const bool measure_bubble = item.entity == &m_player && item.draw_band == live_draw_band;
				if (measure_bubble)
				{
					target.begin_draw_bounds();
				}
				// The ripple, only where the veil carries one and the Graphics toggle allows it (spells.md 4.80).
				draw_entity_rippled(target, item, screen_x, screen_y, extra_seconds, draw_body_at);
				compositor.set_worn_glow_light_queued(false, 0); // the body pass is over: no later draw queues a light
				if (set_shadowed && !m_effects_after_grass)
				{
					draw_set_shimmer(item, extra_seconds);
				}
				if (rect drawn{}; measure_bubble && target.end_draw_bounds(drawn))
				{
					m_bubble_measured = bubble_extent{static_cast<double>(drawn.x - screen_x),
					                                  static_cast<double>(drawn.y - screen_y),
					                                  static_cast<double>(drawn.x + drawn.width - screen_x),
					                                  static_cast<double>(drawn.y + drawn.height - screen_y)};
					m_bubble_has_measure = true;
				}
				if (walk_tested)
				{
					target.end_stamp_test();
				}
			}
		}
		// the over-layer puffs go with the rest of the effect art when it waits for the grass
		if (!m_effects_after_grass)
		{
			draw_over_puffs(target, extra_seconds);
		}
	}

	std::uint8_t in_game_screen::entity_body_alpha(const draw_item& item)
	{
		// status translucency multiplies with the corpse fade (spells.md 4.50 item 20), so the two compose
		return static_cast<std::uint8_t>(
			(static_cast<int>(corpse_alpha_of(item.fade_elapsed)) * static_cast<int>(item.status_body_alpha))
			/ entity_opaque_alpha);
	}

	bool in_game_screen::is_effect_art(const draw_item& item)
	{
		return item.aura_index >= 0 || item.puff_index >= 0 || item.effect_index >= 0 || item.spell_index >= 0
		       || item.arrow_index >= 0 || item.streak_index >= 0 || item.pet_index >= 0;
	}

	void in_game_screen::draw_set_shimmer(const draw_item& item, double extra_seconds)
	{
		const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
		m_set_shadow_trail.draw_shimmer(item.entity->id(), m_context.entities, item.entity->look(), item.entity->action(),
		                                item.entity->animation_frame(), worn_of(item), m_camera.to_screen_x(center.x),
		                                m_camera.to_screen_y(center.y), m_ambient_life_seconds + extra_seconds);
	}

	void in_game_screen::draw_tree_fireflies(renderer& target, const draw_item& item, double extra_seconds,
	                                         bool front_pass)
	{
		const object_art_ref ref = object_art_of(item.object->display_id);
		sprite* const tinted = object_tinted_art(*item.object);
		sprite& art = tinted != nullptr ? *tinted : *ref.art;
		const hb::shared::sprite_sheet::sprite_frame frame = art.get_frame(ref.frame);
		const double time = m_ambient_life_seconds + extra_seconds;
		const double tree_phase = tree_phase_of(item.object->tile_x, item.object->tile_y);
		// the object's anchor as the sprite pass places it, plus the frame's pivot
		const float art_left = static_cast<float>(m_camera.origin_x() + item.object->tile_x * tile_pixels
		                                          - object_anchor_offset + frame.pivot_x);
		const float art_top = static_cast<float>(m_camera.origin_y() + item.object->tile_y * tile_pixels
		                                         - object_anchor_offset + frame.pivot_y);
		const int bug_count = fireflies::count_for(frame.width);
		for (int bug = 0; bug < bug_count; ++bug)
		{
			const fireflies::spot head = fireflies::evaluate(tree_phase, bug, time, frame.width, frame.height);
			if (head.in_front != front_pass)
			{
				continue;
			}
			draw_firefly(target, art_left, art_top, tree_phase, bug, time, frame, head);
		}
	}

	bool in_game_screen::wears_set_shadow(const draw_item& item) const
	{
		// a living, fully visible player only - the smoke never reveals an invisible one
		return item.entity != nullptr && !item.is_creature && item.draw_band == live_draw_band && item.fade_elapsed < 0.0
		       && item.status_body_alpha == opaque_body_alpha
		       && set_visual_of(*item.entity) == static_cast<std::uint8_t>(game::item_set_bonus::dark_knight_shadow);
	}

	bool in_game_screen::has_body_trail(const draw_item& item) const
	{
		return (item.entity == &m_player && !m_ghost_trail.empty()) || wears_set_shadow(item);
	}

	void in_game_screen::draw_body_trails(const draw_item& item, double now)
	{
		// dash afterimage: the captured trail additively just UNDER the player, oldest faintest, so a fading glow
		// follows the lunge in (then the solid player draws on top)
		if (item.entity == &m_player && !m_ghost_trail.empty())
		{
			const std::size_t count = m_ghost_trail.size();
			for (std::size_t i = 0; i < count; ++i)
			{
				const ghost_sample& g = m_ghost_trail[i];
				// rank gradient: BRIGHTEST at the launch end (oldest, i = 0), lightest toward the player (newest). As
				// the trail collapses oldest-first, the bright launch burst snaps inward.
				const double rank = count > 1 ? static_cast<double>(i) / static_cast<double>(count - 1) : 0.0;
				const double intensity = 1.0 - (1.0 - ghost_min_alpha_fraction) * rank;
				const auto alpha = static_cast<std::uint8_t>(std::lround(ghost_base_alpha * intensity));
				if (alpha == 0)
				{
					continue;
				}
				m_context.entities.draw_ghost(m_player.look(), g.action, g.frame, m_camera.to_screen_x(g.world_x),
				                              m_camera.to_screen_y(g.world_y), alpha);
			}
		}
		// the Dark Knights set's left-behind silhouettes (observed by the sprite pass this frame)
		if (wears_set_shadow(item))
		{
			m_set_shadow_trail.draw_trail(item.entity->id(), m_context.entities, m_camera, now);
		}
	}

	void in_game_screen::draw_effect_art(renderer& target, const draw_item& item, double extra_seconds)
	{
		if (item.aura_index >= 0)
		{
			// a status aura at the ground layer, under the entity that owns it (see draw_status_aura)
			draw_status_aura(target, item, extra_seconds);
		}
		else if (item.puff_index >= 0)
		{
			draw_status_puff(target, item, extra_seconds);
		}
		else if (item.effect_index >= 0)
		{
			// a live effect-preview instance at its depth slot: the additive/alpha/none glow over the world
			m_effects.draw_world_sprite(static_cast<std::size_t>(item.effect_index), target, m_camera);
		}
		else if (item.spell_index >= 0)
		{
			// a spell projectile in flight, or its impact burst
			m_spells.draw_world_sprite(static_cast<std::size_t>(item.spell_index), target, m_camera);
		}
		else if (item.arrow_index >= 0)
		{
			// an arrow in flight, turned to its path
			draw_arrow_shot(target, m_arrow_shots[static_cast<std::size_t>(item.arrow_index)]);
		}
		else if (item.streak_index >= 0)
		{
			// a falling rain streak at the tile it lands on (the weather draws it, unchanged look)
			m_weather.draw_falling_streak(target, static_cast<std::size_t>(item.streak_index));
		}
		else if (item.pet_index >= 0)
		{
			draw_pet_part(target, item);
		}
	}

	// HB-0747: the effect art the sprite pass left out, over the grass blades (on High into the late layer, so the light
	// multiply and the composite treat it as before), in the sorted order. Each item is cut by the depth stamp at its
	// sort row so nearer bodies and objects still hide it. Two approximations, both accepted (PM, 2026-10-24): the cut
	// compares the stamp's continuous rows with the item's tile row (ground art at its tile's top edge, the rest at its
	// bottom edge; an aura or a body's trail at its owner's live row) rather than the tile sort itself; and inside the
	// see-through bubble any nearer art, not only a large object, lets the effect show at the bubble's fade, as a
	// character drawn after its occluder does. The ground layer (rain splashes, the walk clicks' rings, the teleport
	// smoke and its blooms) is hidden by every stamped pixel; a dropped item stamps no coverage, so that layer now shows
	// over items.
	void in_game_screen::draw_effects_after_grass(renderer& target, double extra_seconds, bool tap_rings)
	{
		// the tile rows the cut sits at: ground art under whatever stands on its tile, the rest in front of it
		constexpr double ground_art_row_offset = 0.0;
		constexpr double raised_art_row_offset = 1.0;
		const int view_tile_y = depth_view_tile_y();
		const bubble_reveal reveal = m_bubble_amount > 0.0f ? bubble_reveal::faint : bubble_reveal::none;
		bool cutting = false;
		double cut_row = 0.0; // the row the open cut scope was bound at
		// one scope per run of draws at the same row: rebinding a used state's uniforms costs SDL a flush
		const auto cut_at = [&](double row)
		{
			if (cutting && row == cut_row)
			{
				return;
			}
			if (cutting)
			{
				target.end_stamp_test();
			}
			cutting = target.begin_depth_cut(static_cast<float>(depth_row_biased(row, view_tile_y)), reveal);
			cut_row = row;
		};
		// the teleport smoke binds its own shader on the same stamp, so the cut scope closes first
		const auto end_cut = [&]()
		{
			if (cutting)
			{
				target.end_stamp_test();
			}
			cutting = false;
		};
		// art riding a body is cut at the body's live row (its stamp row less the tile centre), so a body walking north
		// never hides its own aura; at rest this is the tile row exactly
		const auto owner_row = [&](double foot_y, double offset)
		{
			return foot_y / tile_pixels - depth_tile_center_row + offset;
		};
		// the ground layer first, under everything stamped: a cut at the nearest-possible row hides it under any art
		constexpr double under_all_art_row = -static_cast<double>(depth_channel_max);
		// HB-0884: opened only for a draw, so an empty ground layer binds no cut
		if (m_weather.has_ground_splashes() || tap_rings)
		{
			cut_at(under_all_art_row);
			m_weather.draw_ground_splashes(target);
		}
		if (tap_rings)
		{
			m_tap_marker.draw(target, m_camera.origin_x(), m_camera.origin_y(), false);
		}
		// the teleport and aim smoke with their mote blooms: open ground only, every stamped pixel keeps it off
		ground_depth open;
		if (m_map_ready && teleport_ground_depth(target, ground_cover::open, open, ground_stamp::depth))
		{
			end_cut();
			m_teleport_smoke.draw_ground(target, m_camera.origin_x(), m_camera.origin_y(), m_camera.view_width(),
			                             m_camera.view_height(), &open);
			m_destination_aim.smoke().draw_ground(target, m_camera.origin_x(), m_camera.origin_y(),
			                                      m_camera.view_width(), m_camera.view_height(), &open);
		}
		for (const draw_item& item : m_draw_items)
		{
			if (item.shadow_only)
			{
				continue;
			}
			if (item.entity != nullptr)
			{
				const double foot_y = entity_render_center(*item.entity, extra_seconds, tile_pixels).y;
				// a body's own trails sit at its slot, under it: the ground offset, so its own stamp covers them
				if (has_body_trail(item))
				{
					cut_at(owner_row(foot_y, ground_art_row_offset));
					draw_body_trails(item, m_ambient_life_seconds + extra_seconds);
				}
				// the set's shimmer over the body, raised like a body aura
				if (wears_set_shadow(item))
				{
					cut_at(owner_row(foot_y, raised_art_row_offset));
					draw_set_shimmer(item, extra_seconds);
				}
				continue;
			}
			if (item.object != nullptr)
			{
				if (object_animations::is_tree(item.object->display_id))
				{
					// the far half of each orbit behind every column the tree stamps (a column's dy may sit behind the
					// anchor), the near half in front of its nearest column
					const bool has_columns = item.depth_columns != nullptr && !item.depth_columns->front_dy.empty();
					const int farthest_dy = has_columns ? std::ranges::min(item.depth_columns->front_dy) : 0;
					const int nearest_dy = item.depth_columns != nullptr ? item.depth_columns->max_front_dy : 0;
					cut_at(item.tile_y + farthest_dy + ground_art_row_offset);
					draw_tree_fireflies(target, item, extra_seconds, false);
					cut_at(item.tile_y + nearest_dy + raised_art_row_offset);
					draw_tree_fireflies(target, item, extra_seconds, true);
				}
				// the smoke over a large object's own art: kept to its pixels nothing nearer has stamped over
				if (item.occluder_index >= 0 && m_smoke_after_grass)
				{
					end_cut();
					draw_teleport_smoke_over(target, m_walk_behind_occluders[static_cast<std::size_t>(item.occluder_index)],
					                         false, ground_stamp::depth);
				}
				continue;
			}
			if (!is_effect_art(item))
			{
				continue;
			}
			const double offset = item.tie > ground_draw_tie ? raised_art_row_offset : ground_art_row_offset;
			if (item.aura_index >= 0)
			{
				const hb::shared::game::entity* owner = m_status_auras[static_cast<std::size_t>(item.aura_index)].subject;
				cut_at(owner != nullptr ? owner_row(entity_render_center(*owner, extra_seconds, tile_pixels).y, offset)
				                        : item.tile_y + offset);
			}
			else if (item.pet_index >= 0)
			{
				// the back ring under its owner, the angel and front ring over it
				const pet_draw& placed = m_pet_draws[static_cast<std::size_t>(item.pet_index)];
				cut_at(owner_row(placed.ground.y, item.pet_front ? raised_art_row_offset : ground_art_row_offset));
			}
			else
			{
				cut_at(item.tile_y + offset);
			}
			draw_effect_art(target, item, extra_seconds);
		}
		end_cut();
		draw_over_puffs(target, extra_seconds);
	}

	void in_game_screen::draw_over_puffs(renderer& target, double extra_seconds)
	{
		// Puffs on the over layer: past the depth sort, so the cloud overlaps every body (HB-0454).
		for (std::size_t p = 0; p < m_puffs.size(); ++p)
		{
			if (m_puffs.at(p).spec.layer != puff_trail_spec::layer_mode::over)
			{
				continue;
			}
			draw_item over{};
			over.puff_index = static_cast<int>(p);
			draw_status_puff(target, over, extra_seconds);
		}
	}

	std::span<const equipped_visual> in_game_screen::worn_of(const draw_item& item) const
	{
		if (item.worn_index < 0 || static_cast<std::size_t>(item.worn_index) >= m_worn_pool.size())
		{
			return {};
		}
		return m_worn_pool[static_cast<std::size_t>(item.worn_index)];
	}

	std::uint8_t in_game_screen::self_set_visual() const
	{
		for (const hb::shared::net::item_set_cache_row& set : m_context.content.item_sets())
		{
			const auto kind = static_cast<game::item_set_bonus>(set.bonus_kind);
			if (kind == game::item_set_bonus::none || game::is_per_attack_set_bonus(kind))
			{
				continue;
			}
			const auto worn = std::count_if(m_context.worn_item_ids.begin(), m_context.worn_item_ids.end(),
			                                [&set](int id)
			                                {
				                                return std::find(set.item_ids.begin(), set.item_ids.end(),
				                                                 static_cast<std::uint16_t>(id)) != set.item_ids.end();
			                                });
			if (worn >= static_cast<std::ptrdiff_t>(set.pieces_required))
			{
				return set.bonus_kind;
			}
		}
		return static_cast<std::uint8_t>(game::item_set_bonus::none);
	}

	std::uint8_t in_game_screen::set_visual_of(const game::entity& subject) const
	{
		if (&subject == &m_player)
		{
			return self_set_visual();
		}
		const auto found = m_remote_entities.find(subject.id());
		return found != m_remote_entities.end() ? found->second.worn_set_visual
		                                        : static_cast<std::uint8_t>(game::item_set_bonus::none);
	}

	std::uint8_t in_game_screen::gm_mode_of(const game::entity& subject) const
	{
		if (&subject == &m_player)
		{
			return m_self_tag;
		}
		const auto found = m_remote_entities.find(subject.id());
		return found != m_remote_entities.end() ? found->second.gm_mode : hb::shared::net::gm_mode_none;
	}

	void in_game_screen::draw_gm_tags(renderer& target, double extra_seconds)
	{
#ifdef DEF_CLAUDE_TESTING
		if (m_staff_tags_hidden)
		{
			return;
		}
#endif
		m_gm_tag.load(target, m_context.archives, m_context.resampler);
		m_bot_tag.load(target, m_context.archives, m_context.resampler);
		if (!m_gm_tag.loaded() && !m_bot_tag.loaded())
		{
			return;
		}
		for (const draw_item& item : m_draw_items)
		{
			// a living GM-mode player, fully visible: the tag never reveals an invisible one
			if (item.shadow_only || item.entity == nullptr || item.is_creature || item.draw_band != live_draw_band ||
			    item.fade_elapsed >= 0.0 || item.status_body_alpha != opaque_body_alpha)
			{
				continue;
			}
			const std::uint8_t tag_value = gm_mode_of(*item.entity);
			if (tag_value == hb::shared::net::gm_mode_none)
			{
				continue;
			}
			gm_tag_art& tag = tag_value == hb::shared::net::gm_mode_bot ? m_bot_tag : m_gm_tag;
			const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
			const int screen_x = m_camera.to_screen_x(center.x);
			const int screen_y = m_camera.to_screen_y(center.y);
			// one box per body, measured once when its masks load: the tag moves with the entity, not the frame
			const entity_hitmask::silhouette_box box = m_hitmask.body_bounds(*item.entity, true);
			const int middle_x = box.valid ? screen_x + (box.left + box.right) / 2 : screen_x;
			const int middle_y = box.valid ? screen_y + (box.top + box.bottom) / 2
			                               : screen_y - gm_tag_art::nominal_body_height / 2;
			tag.draw_world(target, middle_x, middle_y, entity_opaque_alpha);
		}
	}

	void in_game_screen::on_gm_mode_changed(const hb::shared::net::entity_gm_mode_changed& changed)
	{
		const bool on = changed.gm_mode == hb::shared::net::gm_mode_gm; // GM only; a bot is not a GM
		if (changed.object_id == m_player.id())
		{
			m_self_tag = changed.gm_mode;
			m_self_gm_mode = on;
			m_context.wearer_gm_mode = on; // HB-0492: the tooltip stops redding the other side's items
			m_chat.set_viewer_gm(on); // HB-0479: GM world chat opens whatever the side
		}
		else if (const auto found = m_remote_entities.find(changed.object_id); found != m_remote_entities.end())
		{
			found->second.gm_mode = changed.gm_mode;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_entity, "gm_mode", [&](journal_fields& fields)
		{
			fields.add("object_id", changed.object_id).add("gm_mode", static_cast<int>(changed.gm_mode));
		});
#endif
	}

	std::vector<equipped_visual> in_game_screen::build_worn(std::span<const panel_item> equipped) const
	{
		std::vector<equipped_visual> worn;
		worn.reserve(equipped.size());
		for (const panel_item& eq : equipped)
		{
			const item_catalog::item_display* display = item_catalog::get(eq.display_id);
			if (display != nullptr && !display->model.empty())
			{
				// HB-0858: the own gear reads the items cache (W.4); a remote piece carries the wire's worn_glow
				const hb::shared::net::item_cache_row* definition =
				    eq.item_id > 0 ? m_context.content.item_of(static_cast<std::uint16_t>(eq.item_id)) : nullptr;
				worn.push_back(equipped_visual{display->model, eq.worn_slot, eq.display_id,
				                               item_art::color_of_piece(m_context.content, eq.item_id, eq.color_id),
				                               definition != nullptr ? definition->glow : eq.glow});
			}
		}
		return worn;
	}

	void in_game_screen::draw_player_equipment(const game::entity& subject, std::span<const equipped_visual> all_worn,
	                                           int x, int y, std::uint8_t alpha, const color* self_composite)
	{
		// the pieces a 3D body already drew as meshes are not drawn again as sprites
		const std::span<const equipped_visual> worn = m_context.entities.sprite_worn(subject, all_worn);
		if (worn.empty())
		{
			return;
		}
		const auto action = static_cast<std::uint8_t>(subject.action());
		if (self_composite != nullptr)
		{
			m_context.entities.draw_equipment_self_composite(subject.look(), worn, action,
			                                                 subject.animation_frame(), x, y, subject.facing(),
			                                                 alpha, *self_composite);
			return;
		}
		m_context.entities.draw_equipment(subject.look(), worn, action, subject.animation_frame(), x, y,
		                                  subject.facing(), alpha);
	}

	void in_game_screen::draw_player_equipment_under(const game::entity& subject,
	                                                 std::span<const equipped_visual> all_worn, int x, int y,
	                                                 std::uint8_t alpha, const color* self_composite)
	{
		const std::span<const equipped_visual> worn = m_context.entities.sprite_worn(subject, all_worn);
		if (worn.empty())
		{
			return;
		}
		const auto action = static_cast<std::uint8_t>(subject.action());
		if (self_composite != nullptr)
		{
			m_context.entities.draw_equipment_under_body_self_composite(subject.look(), worn, action,
			                                                            subject.animation_frame(), x, y,
			                                                            subject.facing(), alpha,
			                                                            *self_composite);
			return;
		}
		m_context.entities.draw_equipment_under_body(subject.look(), worn, action, subject.animation_frame(), x,
		                                             y, subject.facing(), alpha);
	}

	ground_probe in_game_screen::rain_ground_probe() const
	{
		// TERRAIN passability only (not entity occupancy - rain falls on tiles creatures stand on):
		// walls/rooftops/water-blocked tiles are where the drops must not show
		return [this](float world_x, float world_y)
		{
			return m_map.is_passable(static_cast<int>(std::floor(world_x / tile_pixels)),
			                         static_cast<int>(std::floor(world_y / tile_pixels)));
		};
	}

	void in_game_screen::update_teleport_smoke(renderer& target, double frame_seconds)
	{
		if (m_teleport_smoke.needs_rebuild())
		{
			// once per change to the set, never per frame
			std::vector<game::tile_coord> tiles;
			tiles.reserve(m_teleport_tiles.size());
			for (const std::uint32_t key : m_teleport_tiles)
			{
				tiles.push_back(game::tile_coord{static_cast<int>(key >> tile_key_y_bits),
				                                 static_cast<int>(key & tile_key_y_mask)});
			}
			m_teleport_smoke.rebuild(target, tiles);
			m_teleport_hover.valid = false; // the pad set changed: settle the hover again
		}
		update_teleport_hover();
		m_teleport_smoke.advance(frame_seconds, m_camera.origin_x(), m_camera.origin_y(), m_camera.view_width(),
		                         m_camera.view_height());
		update_destination_aim(target, frame_seconds);
	}

	void in_game_screen::update_destination_aim(renderer& target, double frame_seconds)
	{
		// The patch tracks only once the armed destination spell's wind-up is over, and never over a window.
		const hb::shared::net::spell_cache_row* row = armed_destination_row();
		// HB-0666: an armed placement reuses the same soft patch on the tile it would stand on (red when refused)
		const bool placing = m_item_use_state == item_use_state::placing_object && !m_player_dead;
		if (row != nullptr || placing)
		{
			m_destination_aim.warm_up(target); // before the wind-up ends, so the first snap costs nothing
		}
		const placement_verdict placement = placing ? placement_check() : placement_verdict{};
		const game::tile_coord hover = placing ? placement.tile : tile_at_screen(m_context.mouse_x, m_context.mouse_y);
		// off the map there is no tile to show (and no key to pack it under)
		const bool spell_eligible = row != nullptr && m_cast_arm == spell_arm_state::armed && m_cast_begun
		                            && !is_charging_spell();
		const bool eligible = (spell_eligible || placing) && !m_player_dead && m_phase == phase::entered
		                      && m_warp_fade == warp_fade::none && m_map.in_bounds(hover.x, hover.y)
		                      && !m_dialogs.point_over_any_open_window(m_context);
		destination_aim::verdict verdict = destination_aim::verdict::valid;
		if (eligible && placing)
		{
			verdict = placement.valid ? destination_aim::verdict::valid : destination_aim::verdict::not_walkable;
		}
		else if (eligible)
		{
			verdict = destination_verdict(hover, *row);
		}
		const destination_aim::change change = m_destination_aim.update(target, frame_seconds, eligible, hover, verdict);
#ifdef DEF_CLAUDE_TESTING
		switch (change)
		{
		case destination_aim::change::snapped:
			journal_aim_patch("snap", destination_aim::verdict_name(verdict));
			break;
		case destination_aim::change::hidden:
			journal_aim_patch("hidden", "not_eligible");
			break;
		case destination_aim::change::faded_out:
			journal_aim_patch("faded_out", "locked");
			break;
		case destination_aim::change::none:
		default:
			break;
		}
#endif
		m_destination_aim.smoke().advance(frame_seconds, m_camera.origin_x(), m_camera.origin_y(),
		                                  m_camera.view_width(), m_camera.view_height());
	}

	bool in_game_screen::teleport_ground_depth(const renderer& target, ground_cover cover, ground_depth& depth,
	                                           ground_stamp stamp) const
	{
		// only against a stamp drawn this frame; otherwise the smoke draws unmasked, as before HB-0355
		const bool stamped = stamp == ground_stamp::depth ? m_smoke_after_grass : m_teleport_smoke_tested;
		if (!stamped || !target.ground_depth_available())
		{
			return false;
		}
		depth = ground_depth{};
		depth.cover = cover;
		depth.stamp = stamp;
		return true;
	}

	void in_game_screen::draw_teleport_smoke_over(renderer& target, const walk_behind_occluder& occluder,
	                                              bool light_layer, ground_stamp stamp)
	{
		ground_depth depth;
		if (!teleport_ground_depth(target, ground_cover::over_art, depth, stamp))
		{
			return;
		}
		// the stamped rows only say which pixels are this object's; the depth is each tile against its column's front
		const column_depth_rows rows = object_column_rows(occluder, depth_view_tile_y());
		depth.owner = &rows;
		depth.owner_art = occluder.art;
		const object_front_rows front = front_rows_of(*occluder.object, *occluder.columns);
		if (light_layer)
		{
			m_destination_aim.smoke().draw_light_glow_over(target, m_camera.origin_x(), m_camera.origin_y(),
			                                               m_camera.view_width(), m_camera.view_height(), depth,
			                                               front);
			return;
		}
		m_teleport_smoke.draw_over_art(target, m_camera.origin_x(), m_camera.origin_y(), m_camera.view_width(),
		                               m_camera.view_height(), depth, front);
		m_destination_aim.smoke().draw_over_art(target, m_camera.origin_x(), m_camera.origin_y(),
		                                        m_camera.view_width(), m_camera.view_height(), depth, front);
	}

	std::uint64_t in_game_screen::server_now_ms() const
	{
		if (!m_context.session.has_server_time)
		{
			return 0; // the server clock has not synced yet
		}
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
		                         std::chrono::steady_clock::now() - m_context.session.server_synced_at)
		                         .count();
		const std::chrono::duration<std::uint64_t, std::milli> synced_ms =
			std::chrono::duration<std::uint64_t>(m_context.session.server_unix_seconds);
		return synced_ms.count() + static_cast<std::uint64_t>(std::max<std::int64_t>(0, elapsed));
	}

	std::uint8_t in_game_screen::ground_item_alpha(const ground_item& item) const
	{
		// the owner, an unowned item, or one past its protection window all draw at full opacity; a non-owner
		// during the window draws faded (the live clock lifts the fade itself at expiry, no message needed).
		if (item.owner_id == 0 || item.owner_id == m_player.id())
		{
			return opaque_alpha;
		}
		const std::uint64_t now = server_now_ms();
		if (now == 0 || now >= item.owner_protect_until)
		{
			return opaque_alpha;
		}
		return ground_item_unowned_alpha;
	}
} // namespace hb::client
