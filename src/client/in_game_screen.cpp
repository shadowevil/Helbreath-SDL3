#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "angles.h"
#include "asset_ids.h"
#include "character_select_screen.h"
#include "content_box.h" // draw_eight_slice_scaled - the info panel's trim
#include "content_cache.h"
#include "dialogs.h"
#include "entity_renderer.h"
#include "fireflies.h"
#include "frame_timing.h" // gated internally by DEF_CLAUDE_TESTING
#include "font_cache.h" // the glyph-atlas size cache: post-scaled text takes its atlas from here
#include "game_settings.h"
#include "graphics_settings.h"
#include "item_catalog.h"
#include "lang.h"
#include "light_emitters.h" // object-mounted lights (lamp posts, wall torches) from light_emitters.json
#include "main_menu_screen.h"
#include "object_display_ids.h" // no symbol used here - included so its cell static_asserts are BUILT
#include "object_tree_table.h"
#include "portrait.h"
#include "renderer.h"
#include "screen_manager.h"
#include "sound_manager.h" // the positional-audio listener rides the camera center
#include "sprite.h"
#include "tile_sheet_set.h"
#include "ui_colors.h"  // element_color - the palette a spell's damage number is tinted from
#include "ui_effects.h" // make_glow (the shared radial falloff every soft light draws with)
#include "world_assets.h"

#include "shared/game/creature.h"
#include "shared/game/day_cycle.h" // the day-night clock contract the server paces its pushes against
#include "shared/game/dialogue.h"
#include "shared/game/entity_action.h" // post_action_move_hold_seconds, shared with the server
#include "shared/game/entity_registry.h"
#include "shared/game/item.h"
#include "shared/game/relationship.h"
#include "shared/game/shop.h" // the shared economy rules (the gold item id + the repair-cost formula)
#include "shared/game/spell_magnitude.h" // the tooltip's ranges, by the formula the server's roll uses
#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#ifdef DEF_CLAUDE_TESTING
#include <nlohmann/json.hpp>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <iterator> // make_move_iterator: composing the agent widget report out of two ordered halves
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace units = hb::shared::units;

	constexpr double in_game_screen::clock_shortest_delta(double from, double to)
	{
		double delta = to - from;
		if (delta > clock_half_cycle)
		{
			delta -= clock_full_cycle;
		}
		else if (delta < -clock_half_cycle)
		{
			delta += clock_full_cycle;
		}
		return delta;
	}

	constexpr double in_game_screen::clock_wrapped(double time01)
	{
		if (time01 >= clock_full_cycle)
		{
			return time01 - clock_full_cycle;
		}
		if (time01 < 0.0)
		{
			return time01 + clock_full_cycle;
		}
		return time01;
	}

	game::combatant_identity in_game_screen::identity_of(const game::entity& subject, bool is_player)
	{
		// one place to flatten an entity for relationship() - delegate to the shared builders so the client and
		// server always agree on what a player/creature identity contains.
		return is_player ? game::identity_of_player(static_cast<const game::player&>(subject))
		                 : game::identity_of_creature(subject);
	}

	std::string in_game_screen::faction_label(game::faction team, bool is_player, game::engagement eng,
	                                          bool is_criminal)
	{
		if (is_player && is_criminal)
		{
			switch (team)
			{
			case game::faction::aresden: return std::string(lang::get("world.faction.aresden_criminal"));
			case game::faction::elvine: return std::string(lang::get("world.faction.elvine_criminal"));
			default: return std::string(lang::get("world.faction.criminal"));
			}
		}
		// a faction-aligned CREATURE is a town guard - always a combatant; a faction PLAYER reads their own
		// engagement (civilian / combatant).
		const bool combatant = is_player ? (eng == game::engagement::combatant) : true;
		switch (team)
		{
		case game::faction::traveler: return std::string(lang::get("world.faction.traveler"));
		case game::faction::neutral: return std::string(lang::get("world.faction.neutral"));
		case game::faction::enemy: return std::string(lang::get("world.faction.enemy"));
		case game::faction::aresden:
			return std::string(lang::get(combatant ? "world.faction.aresden_combatant"
			                                       : "world.faction.aresden_civilian"));
		case game::faction::elvine:
			return std::string(lang::get(combatant ? "world.faction.elvine_combatant"
			                                       : "world.faction.elvine_civilian"));
		default: return std::string(lang::get("world.faction.neutral"));
		}
	}

	std::vector<panel_item> in_game_screen::worn_to_panel_items(const std::vector<hb::shared::net::worn_item>& worn)
	{
		std::vector<panel_item> items;
		items.reserve(worn.size());
		for (const hb::shared::net::worn_item& piece : worn)
		{
			panel_item entry;
			entry.display_id = piece.display_id;
			entry.equip_position = piece.equip_position;
			entry.location = static_cast<int>(game::item_location::equipped);
			items.push_back(entry);
		}
		return items;
	}

	void in_game_screen::apply_item_definition(panel_item& entry, const hb::shared::net::item_cache_row& def)
	{
		entry.display_id = static_cast<int>(def.display_id);
		entry.item_type = static_cast<int>(def.item_type);
		entry.item_sub_type = static_cast<int>(def.item_sub_type);
		entry.material_type = static_cast<int>(def.material_type);
		entry.equip_position = static_cast<int>(def.equip_position);
		entry.effect_id = static_cast<int>(def.effect_id);
		entry.effect_type = static_cast<int>(def.effect_type);
		entry.effect_value1 = def.effect_value1;
		entry.effect_value2 = def.effect_value2;
		entry.damage_min = static_cast<int>(def.damage_min);
		entry.damage_max = static_cast<int>(def.damage_max);
		entry.defense = static_cast<int>(def.defense);
		entry.sex_restriction = static_cast<int>(def.sex_restriction);
		entry.sell_price = def.sell_price;
		entry.effect_name = def.effect_name;
		entry.name = def.item_name; // the raw internal name doubles as the loc key (localized at render)
	}

	std::uint8_t in_game_screen::corpse_alpha_of(double fade_elapsed)
	{
		if (fade_elapsed < 0.0)
		{
			return entity_opaque_alpha;
		}
		return static_cast<std::uint8_t>(std::lround(
			(1.0 - std::clamp(fade_elapsed / corpse_fade_seconds, 0.0, 1.0)) * entity_opaque_alpha));
	}

	double in_game_screen::ease_out_back(double t)
	{
		constexpr double c1 = 1.70158;
		constexpr double c3 = c1 + 1.0;
		const double u = t - 1.0;
		return 1.0 + c3 * u * u * u + c1 * u * u;
	}

	double in_game_screen::ease_out_cubic(double t)
	{
		const double u = 1.0 - t;
		return 1.0 - u * u * u;
	}

	double in_game_screen::damage_number_rise_at(double age)
	{
		if (age <= damage_number_pop_seconds)
		{
			return 0.0; // it is still popping in: it has not started to climb
		}
		const double r = std::clamp((age - damage_number_pop_seconds)
		                                / (damage_number_lifetime_seconds - damage_number_pop_seconds),
		                            0.0, 1.0);
		return ease_out_cubic(r) * damage_number_rise_pixels;
	}

	std::string in_game_screen::damage_readout_text(int amount, bool is_heal)
	{
		return is_heal ? "+" + std::to_string(amount) : "-" + std::to_string(amount) + "pts";
	}

	rect in_game_screen::hud_bar_rect()
	{
		return rect{hud_x, hud_y, hud_width, hud_height};
	}

	rect in_game_screen::hud_stance_rect()
	{
		return rect{hud_x + hud_stance_x, hud_y + hud_stance_y, hud_stance_size, hud_stance_size};
	}

	rect in_game_screen::hud_action_cell_rect(int index)
	{
		const int col = index % hud_grid_cols;
		const int row = index / hud_grid_cols;
		return rect{hud_x + hud_grid_x + col * hud_cell_pitch, hud_y + hud_grid_y + row * hud_cell_pitch,
		            hud_cell_pitch, hud_cell_pitch};
	}

	int in_game_screen::hud_action_cell_at(int x, int y)
	{
		for (int i = 0; i < hud_grid_cols * hud_grid_rows; ++i)
		{
			if (hud_action_cell_rect(i).contains(x, y))
			{
				return i;
			}
		}
		return -1;
	}

	rect in_game_screen::fit_action_cell_art(const rect& slot, const hb::shared::sprite_sheet::sprite_frame& art)
	{
		if (art.width == 0 || art.height == 0)
		{
			return slot;
		}
		// contain-fit: the art's own aspect, never stretched to the square slot (its circles stay round)
		const double aspect = static_cast<double>(art.width) / static_cast<double>(art.height);
		int w = slot.width;
		int h = static_cast<int>(std::lround(slot.width / aspect));
		if (h > slot.height)
		{
			h = slot.height;
			w = static_cast<int>(std::lround(slot.height * aspect));
		}
		// drawn a touch under the slot so neighbouring cells never overlap; the hit rect is the full slot (HB-0310)
		w = std::max(1, static_cast<int>(std::lround(w * hud_action_cell_art_scale)));
		h = std::max(1, static_cast<int>(std::lround(h * hud_action_cell_art_scale)));
		return rect{slot.x + (slot.width - w) / 2, slot.y + (slot.height - h) / 2, w, h};
	}

	std::string in_game_screen::format_stat_value(int current, int maximum, stat_value_format mode)
	{
		switch (mode)
		{
		case stat_value_format::current_max:
			return std::format("{} / {}", current, maximum);
		case stat_value_format::percentage:
			return std::format("{}%", maximum > 0
			                                 ? static_cast<int>(std::lround(percent_scale * current / maximum))
			                                 : 0);
		case stat_value_format::numeric:
		default:
			return std::format("{}", current);
		}
	}

	std::string in_game_screen::format_exp_value(std::uint64_t current, std::uint64_t next, exp_value_format mode)
	{
		if (next == 0)
		{
			return std::string(lang::get("world.exp_max"));
		}
		switch (mode)
		{
		case exp_value_format::next_level:
			return std::format("{}", next);
		case exp_value_format::current_next:
			return std::format("{} / {}", current, next);
		case exp_value_format::percentage:
		default:
			return std::format("{}%", static_cast<int>(std::lround(percent_scale * static_cast<double>(current) /
			                                                       static_cast<double>(next))));
		}
	}

	double in_game_screen::beam_plateau_for_rung(int rung)
	{
		constexpr int last_rung = beam_ladder_steps - 1;
		return beam_plateau_max * rung / last_rung;
	}

	int in_game_screen::beam_rung_for(const light_emitter& emitter)
	{
		const double strength = std::clamp(static_cast<double>(emitter.intensity), 0.0, 1.0);
		return static_cast<int>(std::lround(strength * (beam_ladder_steps - 1)));
	}

	float in_game_screen::pool_intensity(const light_emitter& emitter)
	{
		const float lit = emitter.intensity * emitter.flicker_scale;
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

	double in_game_screen::local_shadow_claim(const light_emitter& emitter, double caster_x, double caster_y)
	{
		const double dx = (caster_x - emitter.world_x) / emitter.radius;
		const double dy = (caster_y - emitter.world_y) / emitter.radius_y;
		const double field_distance = std::hypot(dx, dy); // 1 on the pool's ellipse, whatever its aspect
		if (field_distance >= 1.0)
		{
			return 0.0;
		}
		const double field = pool_field_share * glow_falloff(field_distance, 0.0, pool_field_power);
		double beam = 0.0;
		double centre = pool_field_share;
		// The drawn tier's own curve on both draw paths, so the claim matches the light the screen shows.
		if (emitter.hard_edged)
		{
			beam = pool_beam_share * glow_falloff(field_distance / pool_beam_fraction,
			                                      beam_plateau_for_rung(beam_rung_for(emitter)),
			                                      pool_beam_power);
			centre += pool_beam_share;
		}
		double claim = emitter.intensity * lamp_shadow_authority * (field + beam) / centre;
		// The fitting's aim: the same angular test make_cone_glow bakes, evaluated in ground space.
		if (emitter.cone_degrees < full_circle_degrees)
		{
			constexpr double degrees_to_radians = std::numbers::pi / half_circle_degrees;
			const double half_angle =
				std::clamp(static_cast<double>(emitter.cone_degrees), 1.0, full_circle_degrees) * 0.5
				* degrees_to_radians;
			const double solid_angle =
				half_angle * (1.0 - std::clamp(static_cast<double>(emitter.cone_softness), 0.0, 1.0));
			const double facing = emitter.cone_facing_degrees * degrees_to_radians;
			// remainder folds the bearing difference into [-pi, pi], so the fabs below is a true off-axis
			// angle and a cone aimed near 0/360 does not read as pointing the other way
			const double off_axis =
				std::abs(std::remainder(std::atan2(dy, dx) - facing, two_pi));
			if (off_axis >= half_angle)
			{
				return 0.0; // outside the cone: this light does not reach the caster at all
			}
			if (off_axis > solid_angle)
			{
				claim *= 1.0 - smoothstep01((off_axis - solid_angle)
				                             / std::max(min_cone_edge_radians, half_angle - solid_angle));
			}
		}
		return claim;
	}

	bool in_game_screen::object_is_tree(std::uint16_t display_id)
	{
		return display_id < object_tree_table_size && object_tree_table[display_id];
	}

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
		const double wave = tree_sway_weight_a * std::sin(wave_time * tree_sway_speed_a + band_phase)
		    + tree_sway_weight_b * std::sin(wave_time * tree_sway_speed_b + band_phase * tree_sway_phase_ratio_b);
		return amplitude * wave;
	}

	template <typename draw_at_x>
	void in_game_screen::draw_body_in_bands(renderer& target, const band_sway& shape, int foot_x, int foot_y,
	                                        double body_height, double time, double phase, const draw_at_x& draw)
	{
		const int band_count =
			std::max(1, static_cast<int>(std::ceil(body_height / static_cast<double>(body_ripple_band_pixels))));
		const double art_top = static_cast<double>(foot_y) - body_height;
		for (int band = 0; band < band_count; ++band)
		{
			const int band_bottom = foot_y - band * body_ripple_band_pixels;
			const int band_top = band_bottom - body_ripple_band_pixels;
			const int clip_top = band == band_count - 1 ? band_top - body_ripple_clip_reach : band_top;
			const int clip_bottom = band == 0 ? band_bottom + body_ripple_clip_reach : band_bottom;
			const double band_center = (band_top + band_bottom) / 2.0;
			const int offset = static_cast<int>(
				std::lround(band_sway_offset(shape, band_center - art_top, body_height, time, phase)));
			target.push_clip(rect{foot_x - body_ripple_clip_reach, clip_top, 2 * body_ripple_clip_reach,
			                      clip_bottom - clip_top});
			draw(foot_x + offset);
			target.pop_clip();
		}
	}

	std::uint32_t in_game_screen::pack_tile(int x, int y)
	{
		return (static_cast<std::uint32_t>(x) << tile_key_y_bits) | (static_cast<std::uint32_t>(y) & tile_key_y_mask);
	}

	std::string_view in_game_screen::shadow_mode_label(shadow_mode mode)
	{
		switch (mode)
		{
		case shadow_mode::off: return lang::get("world.shadow.off");
		case shadow_mode::crisp: return lang::get("world.shadow.crisp");
		case shadow_mode::crisp_soft: return lang::get("world.shadow.crisp_soft");
		case shadow_mode::soft: return lang::get("world.shadow.soft");
		default: return lang::get("world.shadow.crisp");
		}
	}

	shadow_mode in_game_screen::next_shadow_mode(shadow_mode mode)
	{
		switch (mode)
		{
		case shadow_mode::off: return shadow_mode::crisp;
		case shadow_mode::crisp: return shadow_mode::crisp_soft;
		case shadow_mode::crisp_soft: return shadow_mode::soft;
		case shadow_mode::soft: return shadow_mode::off;
		default: return shadow_mode::crisp;
		}
	}

	bool in_game_screen::is_streamed_aoi(hb::shared::net::message_id id)
	{
		using msg = hb::shared::net::message_id;
		switch (id)
		{
		case msg::entity_appeared:
		case msg::entity_moved:
		case msg::entity_vanished:
		case msg::entity_stopped:
		case msg::entity_equipment_updated:
		case msg::entity_status_changed:
		case msg::object_appeared:
		case msg::object_vanished:
		case msg::ground_item_appeared:
		case msg::ground_item_vanished:
		// Field cells must buffer too: the midpoint swap's m_spells.clear() would wipe the destination's cells.
		case msg::ground_field_appeared:
		case msg::ground_field_vanished:
		case msg::teleport_tile_appeared:
		case msg::teleport_tile_vanished:
#ifdef DEF_CLAUDE_TESTING
		case msg::creature_spawn_region:
#endif
			return true;
		default:
			return false;
		}
	}

	in_game_screen::in_game_screen(screen_context& context, std::string world_host,
	                               std::uint16_t world_port, std::string ticket, std::string character)
		: screen(context), m_character(std::move(character)),
		  m_camera(native_width, native_height, character_anchor_x, character_anchor_y, tile_pixels),
		  m_portrait(context.world.portrait), m_status_overlays(context.world.statuses),
		  m_soft_glow(context.world.lights.soft_glow), m_channel_glow(context.world.lights.channel_glow),
		  m_cone_glows(context.world.lights.cone_glows), m_beam_ladder(context.world.lights.beam_ladder),
		  m_hitmask(context.world.hitmask), m_effects(context.effects)
	{
		m_context.audio.play_ambiance_bed(""); // entering the world ends the shared menu ambiance bed
		m_camera.follow(m_player); // the view tracks the local player by default
		reset_session_view_state(); // a clean dev view-state + run latch for this enter
		apply_camera_zoom(default_camera_zoom); // seat the hard-coded zoom (view size + radii); not a user setting
		register_dialogs();        // before any open() (load_world_map opens the minimap, capture hooks open more)
		m_teleport_smoke.load(m_context.archives); // the smoke's tuning (HB-0348); defaults when the entry is absent
		m_dialogs.open(dialog_id::entering); // the "entering the world" popup, shown until we spawn (or entry fails)
		m_networked = true;        // connected play: predicted steps are validated by the world server
		// Conversation bar buttons go to the wire senders; shop and spell-shop offerings open their window.
		m_npc_bar.on_offering = [this](std::uint32_t guid, std::uint32_t id)
		{
			const game::offering_kind kind = offering_kind_of(guid, id);
			if (kind == game::offering_kind::shop)
			{
				send_shop_open_request(guid, id);
				return;
			}
			if (kind == game::offering_kind::spell_shop)
			{
				send_spell_shop_open_request(guid, id);
				return;
			}
			send_npc_offering_request(guid, id);
		};
		m_npc_bar.on_choice = [this](std::uint32_t guid, std::uint32_t id)
		{ send_npc_choice_request(guid, id); };
		m_npc_bar.on_leave = [this](std::uint32_t guid) { send_npc_leave_request(guid); };
		// the chat input line goes straight to the wire; nothing is echoed locally, so a sent line only
		// appears once the server broadcasts it back (.claude/design/plans/completed/chat_system.md)
		m_chat.on_send = [this](hb::shared::net::chat_channel channel, const std::string& text)
		{ send_chat_request(channel, text); };
		// say never enters the log - it goes over the speaker's head instead, anchored to their entity
		m_chat.on_say = [this](const hb::shared::net::chat_message& line) { m_say.speak(line); };
		// The dead speak on neither channel; a predicate, since death and revive are set in many places.
		m_chat.viewer_dead = [this]() { return m_player_dead; };
		if (!m_connection.begin(world_host, world_port))
		{
			mark_enter_failed("world.enter_failed_connect");
			return;
		}
		// Prime the content cache before the world_enter claim, so item and creature caches land first.
		m_connection.queue(m_context.content
		                       .build_request(std::string(hb::shared::net::cache_default_locale),
		                                      cache_resources::world_enter)
		                       .serialize());
		// then the world-entry claim
		hb::shared::net::world_enter_request request;
		request.character = m_character;
		request.ticket = std::move(ticket);
		m_connection.queue(request.serialize());
	}

	in_game_screen::~in_game_screen()
	{
		// a burning ground field's crackle is a LOOP the mixer holds by handle, and the spell layer is what
		// stops it - so clear that first, or the fire would play on under the menu
		m_spells.clear();
		// leaving the world: positional sounds lose their reference point, so they play flat again
		// (menus never trigger world audio; the next in-world screen re-seats the listener)
		m_context.audio.clear_listener();
		// fade the time-of-day ambiance bed out so it does not linger under the menu ambiance
		m_ambient.stop(m_context.audio);
	}

	void in_game_screen::apply_camera_zoom(float zoom)
	{
		// The world view is the 640x480 view scaled by the zoom: 4:3, native tiles, the UI never zooms.
		m_camera_zoom = zoom;
		const int view_w = static_cast<int>(std::lround(native_width * zoom));
		const int view_h = static_cast<int>(std::lround(native_height * zoom));
		const int anchor_x = static_cast<int>(std::lround(character_anchor_x * zoom));
		const int anchor_y = static_cast<int>(std::lround(character_anchor_y * zoom));
		m_camera.set_viewport(view_w, view_h, anchor_x, anchor_y);
		m_render_radius_tiles = static_cast<int>(std::ceil(base_render_radius_tiles * zoom));
	}

	void in_game_screen::reset_session_view_state()
	{
		// Session-only settings reset per enter; the perf overlay deliberately persists within a session.
		game_settings& g = m_context.game;
		g.debug_grid = false;
		g.debug_path = false;
		g.debug_tints = false;
		g.debug_overview = false;
		g.debug_free_cam = false;
		g.debug_camera_zoom = default_camera_zoom;
		g.debug_minimap_zoom = default_minimap_zoom;
		g.run_toggle = false;
	}

	void in_game_screen::mark_enter_failed(std::string_view reason_id)
	{
		m_phase = phase::failed;
		// Swap the entering popup to the failure notice; its button and Escape return to character select.
		if (auto* entering = m_dialogs.find_as<entering_dialog>(dialog_id::entering))
		{
			entering->show_failure(std::string(lang::get(reason_id)));
		}
	}

	std::string_view in_game_screen::enter_refusal_reason_id(hb::shared::net::world_enter_result result)
	{
		using hb::shared::net::world_enter_result;
		switch (result)
		{
		case world_enter_result::bad_ticket:
			return "world.enter_failed_ticket";
		case world_enter_result::server_error:
			return "world.enter_failed_server";
		case world_enter_result::ok:
		default:
			return "world.enter_failed";
		}
	}

	void in_game_screen::mark_connection_lost()
	{
		m_phase = phase::disconnected;
		// update() stops here, so a teleport fade would stay black over the notice: show the last view instead
		m_warp_fade = warp_fade::none;
		m_dialogs.open(dialog_id::connection_lost);
		hb::log::warning("world connection dropped after entry (map '{}')", m_map_name);
	}

	std::string in_game_screen::localized_map_name() const
	{
		return m_context.content.localization().resolve(hb::shared::game::localization::ns_map, m_map_name,
		                                                hb::shared::game::localization::field_name, m_map_name);
	}

	void in_game_screen::apply_spawn(const hb::shared::net::world_enter_response& spawn)
	{
		m_player.look() = spawn.look;
		// publish the player's sex so the shared item tooltip can flag un-wearable (sex-locked) garments in red
		m_context.wearer_sex = m_player.look().sex;
		m_player.set_id(spawn.object_id);
		m_player.set_direction(spawn.direction);
		m_player.set_tile(static_cast<std::int16_t>(spawn.x), static_cast<std::int16_t>(spawn.y));
		m_player.start_action(game::entity_action::stand_peace);
		m_vitals = {spawn.hp,          spawn.max_hp,           spawn.mp,
		            spawn.max_mp,      spawn.sp,               spawn.max_sp,
		            spawn.hunger,      spawn.max_hunger,       spawn.experience,
		            spawn.experience_next, static_cast<int>(spawn.level)};
		// the seven primary attributes and the unspent point pool; the limits arrive next, in world_rules
		for (std::size_t i = 0; i < m_stats.attributes.size(); ++i)
		{
			m_stats.attributes[i] = static_cast<int>(spawn.stats[i]);
		}
		// the spell book's tooltips quote ranges computed from these stats (build_spell_book_rows), so a book built
		// before they arrived re-binds against the real ones
		m_spell_book_dirty = true;
		m_stats.unspent_points = static_cast<int>(spawn.unspent_stat_points);
		// Warm the wind-up clip so its first cast does not pay the decode.
		m_context.audio.preload(
			sound_bindings::character(sound_bindings::character_sound::cast, m_player.look().sex));
		// our own identity, so relationship() against other entities (cursor + nameplate) reads correctly
		m_player.set_faction(static_cast<game::faction>(spawn.faction));
		m_player.set_engagement(static_cast<game::engagement>(spawn.engagement));
		m_player.set_criminal_count(spawn.criminal_count);
		// the chat log needs the same identity: the id/name decide which lines are OURS, and the side
		// decides whether a faction line carries the traveler's "[Aresden]" / "[Elvine]" tag at all
		m_chat.set_viewer(m_player.id(), m_character, m_player.get_faction());
		m_map_damage_allowed = spawn.damage_allowed != 0;
#ifdef DEF_CLAUDE_TESTING
		const std::string previous_map = m_map_name;
#endif
		m_map_name = spawn.map_name;
		apply_pending_weather_for_current_map(); // the entry weather rides the same flush as this response
		m_phase = phase::entered;
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_map, "map_changed", [&](journal_fields& fields)
		{
			fields.add("from", previous_map)
				.add("to", m_map_name)
				.add("x", spawn.x)
				.add("y", spawn.y)
				.add("reason", "entry");
		});
#endif
		m_dialogs.close(dialog_id::entering); // we are in the world now: dismiss the "entering" popup
		hb::log::info("entered world '{}' as '{}' (object {}) at ({},{})", spawn.map_name, spawn.name,
		              spawn.object_id, spawn.x, spawn.y);
		// Fresh entry: the streamed sets are owned by the spawn/warp reset.
		clear_map_objects();
		m_teleport_tiles.clear();
		m_teleport_smoke.invalidate();
		m_remote_entities.clear();
		// The inventory is character-wide: cleared on entry, never on a warp.
		m_owned_items.clear();
		m_ground_items.clear();
		// No queued intent crosses a map boundary; set explicitly here as on a warp.
		m_pending_interact_id = 0;
		set_pending_object_use(0, pending_use_map_left);
		close_object_window_locally("map_left");
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
#ifdef DEF_CLAUDE_TESTING
		m_creature_spawns.clear();
#endif
		load_world_map();
	}

	void in_game_screen::apply_world_rules(const hb::shared::net::world_rules& rules)
	{
		// the sheet, crit cursor and Level-Up window read these per frame, so a reload shows on the next one
		m_stats.cap = static_cast<int>(rules.stat_cap_per);
		m_stats.total_max = static_cast<int>(rules.stat_total_max);
		m_stats.hand_damage_min = static_cast<int>(rules.hand_damage_min);
		m_stats.hand_damage_max = static_cast<int>(rules.hand_damage_max);
		m_stats.str_damage_bonus_per_mille = static_cast<int>(rules.str_damage_bonus_per_mille);
		m_stats.attack_swing_ms = static_cast<int>(rules.attack_swing_ms);
		m_stats.defense_k = static_cast<int>(rules.defense_k);
		m_stats.defense_cap_per_mille = static_cast<int>(rules.defense_cap_per_mille);
		// time the player's swing animation + pacing to the server's authoritative swing speed, so the
		// animation lasts exactly one swing and the client never swings faster than a hit can land
		m_attack_swing_seconds = static_cast<double>(rules.attack_swing_ms) / units::milliseconds_per_second;
		m_player.set_attack_swing_seconds(m_attack_swing_seconds);
		// the swing is world-wide, so every other player on screen re-times with it (HB-0315)
		for (auto& entry : m_remote_entities)
		{
			if (!entry.second.is_creature)
			{
				static_cast<game::player*>(entry.second.sim.get())->set_attack_swing_seconds(m_attack_swing_seconds);
			}
		}
		// mirror the server's critical reach (basic hand reach + dash distance are fixed constants)
		m_crit_attack_range = static_cast<int>(rules.crit_attack_range);
		// the shop prices with these exact per-mille integers, so the shown price is the debited one
		m_shop_rates.buyback_markup_per_mille = rules.shop_buyback_markup_per_mille;
		m_shop_rates.repair_rate_per_mille = rules.shop_repair_rate_per_mille;
		m_shop_rates.max_buy_quantity = rules.shop_max_buy_quantity;
		refresh_shop_wallet(); // the Repair-All total is priced with the repair rate
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "world_rules", [&](journal_fields& fields)
		{
			fields.add("stat_cap_per", rules.stat_cap_per)
				.add("stat_total_max", rules.stat_total_max)
				.add("attack_swing_ms", rules.attack_swing_ms)
				.add("crit_attack_range", rules.crit_attack_range)
				.add("hand_damage_min", rules.hand_damage_min)
				.add("hand_damage_max", rules.hand_damage_max)
				.add("str_damage_bonus_per_mille", rules.str_damage_bonus_per_mille)
				.add("defense_k", rules.defense_k)
				.add("defense_cap_per_mille", rules.defense_cap_per_mille)
				.add("shop_buyback_markup_per_mille", rules.shop_buyback_markup_per_mille)
				.add("shop_repair_rate_per_mille", rules.shop_repair_rate_per_mille)
				.add("shop_max_buy_quantity", rules.shop_max_buy_quantity);
		});
#endif
	}

	void in_game_screen::apply_warp(const hb::shared::net::world_warp& warp)
	{
		// Snap to the destination behind full black, then drop the old map's AOI; the buffered new AOI is
		// flagged for replay, which drains in this same frame's pump before the draw.
		clear_map_objects();
		m_teleport_tiles.clear();
		m_teleport_smoke.invalidate();
		m_remote_entities.clear();
		m_ground_items.clear();
		// Queued intents are anchored to guids on the map just left; abandon them (the "talk survives a warp" bug).
		m_pending_interact_id = 0;
		set_pending_object_use(0, pending_use_map_left);
		close_object_window_locally("map_left"); // its object streamed out with the map
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		// The queued path was plotted over the old map's grid.
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
		// Held-button flags mirror physical input and are left alone; overlays anchored to the old map are dropped.
		m_damage_numbers.clear();
		m_pending_impacts.clear();
		m_pending_hit_sounds.clear(); // the recoils they would sound belong to bodies on the map being left
		// ...and the beat schedules they were being anchored onto: the casts they describe happened on the map
		// being left, and a hit for one of them can no longer arrive.
		m_resolved_casts.clear();
		// Same reasoning for the overhead say lines: every one of them is anchored to an entity on the map
		// being left, and m_remote_entities has just been emptied out from under them.
		m_say.clear();
		// Live spells and effects sit at absolute pixels on the map being left.
		m_spells.clear();
		m_effects.clear();
		// The wind-up is interrupted by the warp; its circle handle is stale, and the voice is stopped.
		m_server_cast_seconds = 0.0;
		m_charge_effect = invalid_effect_handle;
		m_context.audio.stop(m_charge_voice);
		m_charge_voice = invalid_voice_handle;
		// ...and the ARM behind it. The server cancelled the cast on its side, so leaving the book's row lit
		// on the new map would offer a click that has nothing armed behind it any more.
		disarm_spell();
#ifdef DEF_CLAUDE_TESTING
		m_creature_spawns.clear();
#endif
		m_warp_replay_ready = true;

		m_player.set_tile(warp.x, warp.y);
		m_player.set_direction(warp.direction);
		// The stance-aware stand pose, so a warp keeps a held combat stance.
		m_player.start_rest();
		// a warp is the resurrection for a dead player: clear the dead state and close the "You have died" window
		// (the revive server-warps us home). A normal (non-death) teleport clears an already-false flag - harmless.
		if (m_player_dead)
		{
			m_player_dead = false;
			m_dialogs.close(dialog_id::revive);
			// A standing resurrection offer goes too: the server clears it silently when the player revives.
			m_dialogs.close(dialog_id::resurrect_offer);
		}
#ifdef DEF_CLAUDE_TESTING
		const std::string previous_map = m_map_name;
#endif
		m_map_name = warp.map_name;
		apply_pending_weather_for_current_map(); // the destination's weather rides the same flush as this warp
		m_map_damage_allowed = warp.damage_allowed != 0;
#ifdef DEF_CLAUDE_TESTING
		// recorded at the fade MIDPOINT, where the swap actually happens - the same instant the
		// player's authoritative tile moves, so the event and the visible world agree
		journal_record(journal_channel::state_map, "map_changed", [&](journal_fields& fields)
		{
			fields.add("from", previous_map)
				.add("to", m_map_name)
				.add("x", warp.x)
				.add("y", warp.y)
				.add("reason", "warp");
		});
#endif

		load_world_map(); // loads m_map + tile atlas + minimap + objects.pak art for the new map
		hb::log::info("warped to '{}' at ({},{})", m_map_name, warp.x, warp.y);
	}

	void in_game_screen::begin_warp(const hb::shared::net::world_warp& warp)
	{
		// Teleport transition: fade out, swap maps at full black (apply_warp), fade in; input locked throughout.
		m_pending_warp = warp;
		m_warp_fade = warp_fade::out;
		m_warp_fade_seconds = 0.0;
		// A revive is a warp: hold the dying pose through the fade-out and close the death window now.
		if (m_player_dead)
		{
			m_dialogs.close(dialog_id::revive);
			m_dialogs.close(dialog_id::resurrect_offer); // the offer dies with the death, at the fade's start
		}
		else
		{
			m_player.start_rest(); // idle on the tile while the screen fades out - stance-aware (combat keeps combat)
		}
		// start this warp's AOI buffer clean: a second (server-forced) warp arriving mid-fade restarts the fade
		// here, and any AOI buffered for the abandoned destination must not bleed into the new one's replay.
		m_warp_aoi_buffer.clear();
		m_warp_replay_ready = false;

		// The old map's AOI stays on screen until full black; the path goes now so nothing re-paths on landing.
#ifdef DEF_CLAUDE_TESTING
		agent_walk_hint("map_changed");
#endif
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
		m_mouse_held = false;
		m_unconfirmed_moves = 0;
	}

	void in_game_screen::load_world_map()
	{
		// The tile layout is a local asset; a missing or broken map is non-fatal, so this never throws.
		try
		{
			// Tile sheets decode lazily, only inside this scope; a decode escaping it is reported as a fault.
			const tile_sheet_load_scope load_scope;

			const std::filesystem::path map_path = map_file_path(m_context.asset_root, m_map_name);
#ifdef DEF_CLAUDE_TESTING
			const auto load_t0 = std::chrono::steady_clock::now();
#endif
			// the map the Start click's prefetch already read, else read it now
			tile_sheet_cache& sheets = m_context.world.tiles;
			if (std::optional<hb::shared::game::map_data> prefetched = sheets.take_prefetched_map(map_path))
			{
				m_map = std::move(*prefetched);
			}
			else
			{
				m_map = hb::shared::game::load_map(map_path);
			}

			// An active holiday re-skins building-interior ground; its overlay loads once and is reused across maps.
			if (m_active_holiday != hb::shared::game::holiday::none && m_loaded_holiday != m_active_holiday)
			{
				const std::string tag(hb::shared::game::holiday_tag(m_active_holiday));
				m_holiday_tiles.load(m_context.archives, tag);
				m_loaded_holiday = m_active_holiday;
			}
			tile_sheet_set* overlay_sheets = nullptr;
			const std::unordered_map<std::uint16_t, hb::shared::game::tile_sheet_cell>* overlay_cells = nullptr;
			if (m_active_holiday != hb::shared::game::holiday::none && m_holiday_tiles.is_loaded())
			{
				overlay_sheets = &m_holiday_tiles.sheets();
				overlay_cells = &m_holiday_tiles.cells();
			}
#ifdef DEF_CLAUDE_TESTING
			const auto load_t1 = std::chrono::steady_clock::now();
#endif
			m_map_ready = m_tiles.build(m_context.target, sheets, m_map.tile_id, overlay_sheets, overlay_cells);
			sheets.trim(); // the atlas holds its copy now, so the cache may drop what is over its budget
#ifdef DEF_CLAUDE_TESTING
			const auto load_t2 = std::chrono::steady_clock::now();
			const auto as_ms = [](auto from, auto to)
			{ return std::chrono::duration<double, std::milli>(to - from).count(); };
			// The two spans mean what they say now: sheet decode used to hide inside the first one (the
			// group loaded eagerly), and since it is per sheet it belongs to the atlas build that asks for it.
			hb::log::info("map load timing: map read + sheet directory {:.1f} ms, atlas build (incl. sheet "
			              "decode) {:.1f} ms",
			              as_ms(load_t0, load_t1), as_ms(load_t1, load_t2));
#endif
			if (!m_map_ready)
			{
				hb::log::warning("map '{}' tiles unavailable - drawing the player without ground", m_map_name);
			}
			// the world light's normalized parameters resolve against this map's pixel size
			m_light.set_map_size(m_map.width * tile_pixels, m_map.height * tile_pixels);
			// the map's lighting environment: interiors pin to noon, underground maps to full night;
			// update() applies the pin every frame, so warping between environments just works
			m_map_light = map_environment::light_of(m_map_name);
			// point the minimap at this map's pre-baked LOD pyramid group (missing -> empty, no-op draw)
			m_minimap.load(m_context.target, m_context.world.minimaps, "sprites/minimaps/" + m_map_name, m_map);
			// The map's theme by internal-name prefix (the original's rule); an already-playing track does not restart.
			m_context.audio.play_music(sound_bindings::music_for_map(m_map_name));
		}
		catch (const std::exception& error)
		{
			hb::log::warning("could not load map '{}': {}", m_map_name, error.what());
			m_map_ready = false;
		}

		load_map_objects();
		// update() reconciles the minimap dialog each frame against the setting and the map's minimap data.
	}

	std::size_t in_game_screen::draw_map(renderer& target)
	{
		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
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

	void in_game_screen::load_map_objects()
	{
		// objects.pak is preloaded at the loading screen; this is the fallback for boot paths that skip it.
		if (m_context.object_shadows.is_loaded())
		{
			return;
		}
		static_cast<void>(
			m_context.object_sprites.load_group(m_context.target, m_context.archives, "sprites/objects"));
		static_cast<void>(m_context.object_shadows.load(m_context.archives, "sprites/objects"));
	}

	void in_game_screen::draw_swaying_tree(renderer& target, sprite& sheet, std::size_t frame_index,
	                                       const hb::shared::sprite_sheet::sprite_frame& frame, float art_left,
	                                       float art_top, double time, double phase, const color& tint,
	                                       tint_blend blend)
	{
		// Whole-pixel band offsets never resample or gap; the bottom band rounds to 0, pinning the trunk.
		const int base_x = static_cast<int>(std::lround(art_left));
		const int base_y = static_cast<int>(std::lround(art_top));
		for (int band_top = 0; band_top < frame.height; band_top += tree_sway_band_pixels)
		{
			const int band_bottom =
				std::min(band_top + tree_sway_band_pixels, static_cast<int>(frame.height));
			const double band_center = (band_top + band_bottom) / 2.0;
			const int offset = static_cast<int>(
				std::lround(band_sway_offset(tree_sway_shape, band_center, frame.height, time, phase)));
			sheet.draw_region_tinted(target, frame_index,
			                         rect{0, band_top, frame.width, band_bottom - band_top},
			                         base_x + offset, base_y + band_top, tint, blend);
		}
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
			// project_from is the shared rule, so a lamp's shadow follows the same geometry as the sun's.
			winner.projection = light_source::project_from(emitter.world_x, emitter.world_y, emitter.height,
			                                              claim, world_x, world_y);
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
		if (item.object != nullptr)
		{
			if (!object_casts_shadow(item.object->display_id))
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

	void in_game_screen::gather_object_lights()
	{
		// Object-mounted lights declare one emitter each, in world pixels. A lamp is on or off (user, 2026-07-29),
		// switched at nightfall with hysteresis so a clock nudge cannot blink it.
		constexpr double lamp_light_night = 0.35; // dark enough that the lamps are struck
		constexpr double lamp_douse_night = 0.28; // and light enough, again, that they are put out
		const double night = 1.0 - m_light.time_strength();
		m_object_lights_on = m_object_lights_on ? night > lamp_douse_night : night >= lamp_light_night;
		if (!m_object_lights_on)
		{
			return;
		}
		for (const auto& [object_id, object] : m_map_objects)
		{
			const light_emitters::object_lights* lights = light_emitters::find(object.display_id);
			if (lights == nullptr)
			{
				continue;
			}
			const game::object_sheet_cell cell = game::object_sheet_cell_of(object.display_id);
			const hb::shared::sprite_sheet::sprite_frame frame =
				m_context.object_sprites[cell.sprite].get_frame(cell.frame);
			// the art's top-left = tile anchor + the frame's own pivot; the emitter and the authored pool
			// centre are both art-local from there
			const double art_left = object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x;
			const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
			for (const light_emitters::light_source_def& light : lights->sources)
			{
				light_emitter emitter;
				emitter.world_x = art_left + light.ambient_x;
				emitter.world_y = art_top + light.ambient_y;
				// how far the flame sits above the pool it casts - the authored gap between the emitter and
				// its ground centre, which is what a lamp's shadow length is derived from
				emitter.height = static_cast<double>(light.ambient_y - light.y);
				// A multi-tile object sorts on its own tile, so all of a post's heads share one depth.
				emitter.depth_tile_y = object.tile_y;
				emitter.depth_tile_x = object.tile_x;
				emitter.shape = light_shape::radial;
				// Both axes: the pool is an ellipse because the ground is seen at an angle.
				emitter.radius = light.ambient_radius_x;
				emitter.radius_y = light.ambient_radius_y;
				emitter.tint = light.tint;
				// The emitter's actual strength; each tier takes its own share at its own draw, with no night term.
				emitter.intensity = light.brightness;
				emitter.visible_source = true; // there is a flame in the glass, and it should show
				// THE FITTING, not just the flame: which way it throws, how tight its own glow is, and how it
				// sways. All authored, all optional, all defaulting to what a bare flame did before.
				emitter.cone_degrees = light.cone_degrees;
				emitter.cone_facing_degrees = light.cone_facing_degrees;
				emitter.cone_softness = light.cone_softness;
				emitter.halo_radius = light.halo_radius;
				if (light.halo_tint_authored)
				{
					emitter.halo_tint = light.halo_tint;
				}
				// The flame gutters in brightness and aim; phases differ per lamp and per half, so it never pulses in
				// unison.
				if (light.flicker > 0.0f || light.flicker_sway_degrees > 0.0f)
				{
					const double t = m_ambient_life_seconds / light.flicker_seconds;
					const double seed = emitter.world_x * 0.017 + emitter.world_y * 0.011;
					// BRIGHTNESS ONLY - see light_emitter::flicker_scale. Multiplying `intensity` here is what
					// made the beam's quantised plateau hop rungs and the pool appear to change size.
					emitter.flicker_scale = static_cast<float>(1.0 + light.flicker * flame_noise(t + seed));
					emitter.cone_facing_degrees += static_cast<float>(
						light.flicker_sway_degrees * flame_noise(t * 0.83 + seed + flame_sway_phase));
				}
				m_lights.push(emitter);
			}
		}
	}

	void in_game_screen::gather_status_lights(double extra_seconds)
	{
		// A treated body that shines (user, 2026-09-10): an emitter lifts the night where Berserk stands.
		// No shadows, occludable, not weather-dimmed, soft; centred up the body but compared at the foot row.
		constexpr double flicker_phase_per_id = 0.37;
		// A retired corpse's fade reaches the pool, so the light dissolves with the body (spells.md 4.79).
		const auto push_status_light = [&](const game::entity& subject, const status_overlay_fade& fade,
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
			emitter.depth_row_override = foot.y / tile_pixels;
			emitter.depth_tile_y = subject.tile_y();
			emitter.depth_tile_x = subject.tile_x();
			emitter.shape = light_shape::radial;
			emitter.radius = light.radius;
			emitter.radius_y = light.radius_y;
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
			m_lights.push(emitter);
		};
		for (const auto& remote : m_remote_entities)
		{
			if (remote.second.sim != nullptr)
			{
				const std::uint8_t corpse_alpha = corpse_alpha_of(remote.second.fade_elapsed);
				push_status_light(*remote.second.sim, remote.second.status_fade, corpse_alpha);
				push_status_light(*remote.second.sim, remote.second.status_veil_fade, corpse_alpha);
			}
		}
		// the local body is never a retired corpse - it holds its dying pose until the revive warp
		push_status_light(m_player, m_player_status_fade, entity_opaque_alpha);
		push_status_light(m_player, m_player_status_veil_fade, entity_opaque_alpha);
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
			if (!object_is_tree(object.display_id))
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
			const game::object_sheet_cell cell = game::object_sheet_cell_of(object.display_id);
			const hb::shared::sprite_sheet::sprite_frame frame =
				m_context.object_sprites[cell.sprite].get_frame(cell.frame);
			// the SAME phase and clock the drawn bugs use, so the light is on the bug rather than near it -
			// this is the whole point of fireflies::evaluate being a pure function of (tree, bug, time)
			const double tree_phase =
				object.tile_x * tree_phase_per_tile_x + object.tile_y * tree_phase_per_tile_y;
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

	void in_game_screen::build_draw_items(double extra_seconds)
	{
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		const bool shadows_on = m_context.graphics.shadow != shadow_mode::off;

		// draw_item and its sort rule live in the header, shared by the shadow and sprite passes.
		constexpr int streak_draw_tie = air_draw_tie; // a streak draws after the object/entity on its tile
		std::vector<draw_item>& items = m_draw_items;
		items.clear(); // keeps the capacity: the steady state allocates nothing
		items.reserve(m_map_objects.size() + m_remote_entities.size() + 1);

		for (const auto& entry : m_map_objects)
		{
			const map_object& object = entry.second;
			// HB-0340: by the art rect, not the anchor, so a building whose anchor is off-view still draws
			const object_art_extent extent = object_art_extent_of(object.display_id);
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
		// Status auras get their own renderable and tie: ground under the feet, overhead in the air.
		m_status_auras.clear();
		m_status_statics.clear();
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
			                  remote.second.dead ? corpse_draw_band : live_draw_band, fade_alpha, items);
		}
		push_status_auras(m_player, true, m_player_statuses, m_player_dead ? corpse_draw_band : live_draw_band,
		                  status_body_alpha_of(m_player_status_veil_fade), items);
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
		for (std::size_t s = 0; s < m_spells.world_sprite_count(); ++s)
		{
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
			}
		}
	}

	//=============================================================================
	// Status auras (spells.md 4.39, spell_rendering.md D.4): stateless, drawn at the entity's current position
	// from a global frame counter, so they follow, die with the entity and pulse in unison.
	//=============================================================================

	const in_game_screen::status_aura_art* in_game_screen::aura_art_of(const std::string& display_id,
	                                                                   std::string_view& out_key)
	{
		if (const auto found = m_status_aura_art.find(display_id); found != m_status_aura_art.end())
		{
			out_key = found->first;
			// frame_count 0 is the NEGATIVE memo (see below) - a key effects.json does not carry, remembered
			// so the failed lookup and its warning happen once rather than sixty times a second
			return found->second.frame_count > 0 ? &found->second : nullptr;
		}
		// First sight of this aura: its effects.json lookups (string-keyed, allocating) run once.
		status_aura_art art;
		int frame_start = -1;
		int frame_count = -1;
		m_effects.window_of(display_id, frame_start, frame_count);
		if (frame_start < 0 || frame_count <= 0)
		{
			// No such effect: draw nothing, but say so once, since a mis-keyed aura looks like no aura on screen.
			hb::log::warning("status aura: no effect '{}' in effects.json - that status draws no aura",
			                 display_id);
			art.frame_count = 0;
			const auto refused = m_status_aura_art.emplace(display_id, art);
			out_key = refused.first->first;
			return nullptr;
		}
		art.frame_start = frame_start;
		art.frame_count = frame_count;
		art.frame_ms = std::max(1.0, m_effects.frame_ms(display_id));
		art.blend = m_effects.default_blend(display_id);
		// Load the sheet once; draw_frame is a silent no-op for art never loaded.
		m_effects.preload(display_id, m_context.target, m_context.archives);
		// The ground line is a FLOOR: only a sheet whose ink floats entirely above it is pulled down.
		// Derived rather than transcribed; it lands within a few px of 1999's per-sheet offsets (spells.md 4.43).
		int ink_top = 0;
		int ink_bottom = 0;
		if (m_effects.frame_extent_y(display_id, art.frame_start, art.frame_count, ink_top, ink_bottom))
		{
			art.ink_bottom = ink_bottom;
			art.ground_offset_y = std::max(0, aura_ground_line - ink_bottom);
			hb::log::debug("status aura '{}': ink {}..{} in anchor space, ground offset +{}", display_id,
			               ink_top, ink_bottom, art.ground_offset_y);
		}
		// The horizontal offset centres the sheet's ink on the anchor; it matches 1999's hand-typed x to 1 px.
		// Truncating division on purpose: it lands 75/100/0 against 1999's 75/101/0.
		int ink_left = 0;
		int ink_right = 0;
		if (m_effects.frame_extent_x(display_id, art.frame_start, art.frame_count, ink_left, ink_right))
		{
			art.center_offset_x = -(ink_left + ink_right) / aura_center_divisor;
			hb::log::debug("status aura '{}': ink {}..{} across in anchor space, centre offset {:+}", display_id,
			               ink_left, ink_right, art.center_offset_x);
		}
		const auto inserted = m_status_aura_art.emplace(display_id, art);
		out_key = inserted.first->first;
		return &inserted.first->second;
	}

	void in_game_screen::push_status_auras(const hb::shared::game::entity& subject, bool is_player,
	                                       std::span<const hb::shared::net::active_status_entry> statuses,
	                                       int band, std::uint8_t fade_alpha, std::vector<draw_item>& items)
	{
		for (const hb::shared::net::active_status_entry& live : statuses)
		{
			// Only the status cache can say what the id is; a miss draws nothing rather than a guess.
			const hb::shared::net::status_effect_cache_row* row = m_context.content.status_effect_of(
				live.status_effect_id);
			if (row == nullptr)
			{
				continue; // unknown to the cache - the resource has not been delivered yet
			}
			// The authored presentation, looked up first because it can choose the sheet as well as place it.
			const status_overlay* authored = m_status_overlays.find(row->internal_name);
			// Static electricity rides the same record but draws after the light layer; a corpse carries none.
			if (authored != nullptr && authored->has_static && band != corpse_draw_band)
			{
				m_status_statics.push_back(status_static_draw{&subject, is_player, &authored->static_charge,
				                                              static_cast<double>(fade_alpha) / entity_opaque_alpha});
			}
			// The server's sheet wins; the authored one only fills a blank column (spells.md 4.53).
			const std::string& sheet_id = !row->display_id.empty() ? row->display_id
			                              : authored != nullptr   ? authored->aura_effect
			                                                      : row->display_id;
			if (sheet_id.empty())
			{
				continue; // a status that authors no aura on either side - still the common case
			}
			std::string_view key;
			const status_aura_art* art = aura_art_of(sheet_id, key);
			if (art == nullptr)
			{
				continue;
			}
			// Ground, overhead or body; no record means ground. Ground and body differ only in the tie.
			const status_aura_anchor anchor = authored != nullptr ? authored->aura_anchor
			                                                     : status_aura_anchor::ground;
			const bool overhead = anchor == status_aura_anchor::overhead;
			const bool over_entity = anchor != status_aura_anchor::ground;
			draw_item d;
			d.draw_band = band; // the body's own plane, so the ring never floats out from under a corpse
			d.tile_y = subject.tile_y();
			d.tile_x = subject.tile_x();
			// A ring is a decal the entity stands in front of; overhead and body take the air tie and draw over it.
			d.tie = over_entity ? air_draw_tie : ground_draw_tie;
			d.aura_index = static_cast<int>(m_status_auras.size());
			items.push_back(d);
			// Overhead hangs the sheet's lowest ink on this entity's silhouette top (1999's per-type height, derived).
			// Body takes the ground branch, so test `overhead`, not `over_entity`.
			const int offset_y = overhead ? m_hitmask.silhouette_top(subject, is_player) - art->ink_bottom
			                              : art->ground_offset_y;
			// AND ITS COLOUR-MOD, from the same authored record. Absent on all but the ward that shares its
			// sheet with another (statuses.json `aura_tint`), so nothing that already drew moves a pixel.
			std::optional<color> tint;
			if (authored != nullptr && authored->has_aura_tint)
			{
				tint = authored->aura_tint;
			}
			m_status_auras.push_back(status_aura_draw{&subject, art, key, offset_y, tint, fade_alpha});
		}
	}

	void in_game_screen::draw_status_aura(renderer& target, const draw_item& item, double extra_seconds)
	{
		const status_aura_draw& aura = m_status_auras[static_cast<std::size_t>(item.aura_index)];
		if (aura.subject == nullptr || aura.art == nullptr || aura.alpha == 0)
		{
			return;
		}
		// THE GLOBAL CLOCK, not a per-entity one - see m_status_aura_seconds. The modulo is taken in 64-bit
		// because this counter runs for the whole session and a 32-bit millisecond count is only 24 days.
		const auto elapsed_ms = static_cast<std::int64_t>(m_status_aura_seconds * units::milliseconds_per_second);
		const auto step = static_cast<std::int64_t>(elapsed_ms / aura.art->frame_ms);
		const int frame = aura.art->frame_start +
		                  static_cast<int>(step % static_cast<std::int64_t>(aura.art->frame_count));
		// the entity's LIVE interpolated foot point, the same one its body is drawn at, so the ring slides
		// with a walking player instead of snapping tile to tile
		const world_point center = entity_render_center(*aura.subject, extra_seconds, tile_pixels);
		// Placed and centred on the entity, frame pivots intact, tinted by the authored colour-mod
		// and faded with the body (spells.md 4.79).
		m_effects.draw_frame(target, m_camera, aura.effect_id, frame, center.x + aura.art->center_offset_x,
		                     center.y + aura.offset_y, aura.art->blend, aura.tint, aura.alpha);
	}

	//=============================================================================
	// Static electricity on a body draws after the light layer so night cannot dim it,
	// through the depth compare at the body's row so a nearer sprite still cuts it.
	//=============================================================================

	void in_game_screen::draw_status_statics(renderer& target, double extra_seconds, bool depth_lit_wanted,
	                                         int depth_view_tile_y)
	{
		// A floor on the measured height, for art the hit masks cannot resolve - silhouette_top then returns a
		// safe default that can sit at the foot, and static over a body with no height would draw nothing at all.
		constexpr double min_body_height = tile_pixels;
		const double seconds = m_status_aura_seconds + extra_seconds;
		for (const status_static_draw& crackle : m_status_statics)
		{
			if (crackle.subject == nullptr || crackle.spec == nullptr || crackle.strength <= 0.0)
			{
				continue;
			}
			const world_point foot = entity_render_center(*crackle.subject, extra_seconds, tile_pixels);
			// silhouette_top is NEGATIVE above the foot, so the height is its negation - measured off the current
			// animation frame, so the web follows a body that crouches or rears
			const double body_height =
				std::max(min_body_height,
				         -static_cast<double>(m_hitmask.silhouette_top(*crackle.subject, crackle.is_player)));
			const bool depth_lit =
				depth_lit_wanted
				&& target.begin_depth_lit(
					static_cast<float>(depth_row_biased(foot.y / tile_pixels, depth_view_tile_y)), pool_depth_softness);
			m_static_electricity.draw(target, m_camera, *crackle.spec, foot, body_height, crackle.subject->id(),
			                          seconds, crackle.strength);
			if (depth_lit)
			{
				target.end_depth_lit();
			}
		}
	}

	//=============================================================================
	// Status body overlays (spells.md 4.47, 4.50, 4.53, 4.76): one winning treatment plus a translucent veil,
	// the veil dissolving the treated body as a whole; the model table lives in status_overlays.h.
	//=============================================================================

	void in_game_screen::advance_status_overlay(
		std::span<const hb::shared::net::active_status_entry> statuses, std::uint32_t revision,
		std::chrono::steady_clock::time_point received_at, status_body_layer layer, bool dead,
		status_overlay_fade& fade, double step_seconds) const
	{
		const status_overlay* winner = nullptr;
		const hb::shared::net::active_status_entry* winning_entry = nullptr;
		for (const hb::shared::net::active_status_entry& live : statuses)
		{
			// the same resolution the aura makes, and for the same reason: the wire carries a bare integer,
			// and a cache miss means the resource has not arrived yet - so draw nothing rather than guess
			const hb::shared::net::status_effect_cache_row* row =
				m_context.content.status_effect_of(live.status_effect_id);
			if (row == nullptr || row->internal_name.empty())
			{
				continue;
			}
			const status_overlay* authored = m_status_overlays.find(row->internal_name);
			if (authored == nullptr || !authored->treats_body() || authored->layer() != layer)
			{
				// Only body treatments compete, and only against records on the same layer.
				continue;
			}
			// HIGHEST PRIORITY WINS OUTRIGHT - see status_overlays.h. Strictly greater, so a tie keeps the
			// one the server listed first rather than the last one scanned.
			if (winner == nullptr || authored->priority > winner->priority)
			{
				winner = authored;
				winning_entry = &live;
			}
		}

		// The fade target: 1 while a tinting status is on, following its countdown tail so it ebbs by expiry.
		double target = 0.0;
		if (winner != nullptr && winning_entry != nullptr)
		{
			// ADOPT THE WINNER'S COLOUR AND ITS RAMPS. On a swap the level is deliberately NOT reset: two
			// statuses handing over should change hue, not blink through transparent.
			fade.overlay = winner->overlay;
			// The whole treatment travels together; one record wins each layer (spells.md 4.53, 4.76).
			fade.model = winner->model;
			fade.offset_r = winner->offset_r;
			fade.offset_g = winner->offset_g;
			fade.offset_b = winner->offset_b;
			fade.casts_shadow = winner->casts_shadow;
			fade.body_alpha = winner->body_alpha;
			// AND ITS RIPPLE (spells.md 4.80). It carries no phase to disturb on a swap - it waves on the ambient
			// clock - so a veil handing over changes how far the rows move and never jumps them to a new point.
			fade.ripple = winner->ripple;
			// AND ITS LIGHT, for the same reason: it is part of the look, and it has to outlive the status so the
			// pool ebbs with the glow rather than going out under it.
			fade.light = winner->light;
			fade.priority = winner->priority;
			fade.fade_in_seconds = winner->fade_in_seconds;
			fade.fade_out_seconds = winner->fade_out_seconds;
			// Re-seed the absolute deadline only when the server spoke or the winner changed; a stall cannot skew it.
			if (fade.seeded_revision != revision || fade.status_id != winning_entry->status_effect_id)
			{
				fade.seeded_revision = revision;
				fade.status_id = winning_entry->status_effect_id;
				// 0 on the wire means "no duration" - a status that holds until it is removed
				fade.timed = winning_entry->remaining_ms > 0;
				fade.expires_at = received_at + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
					std::chrono::duration<double>(static_cast<double>(winning_entry->remaining_ms) /
				                                  units::milliseconds_per_second));
			}
			const double remaining_seconds =
				fade.timed ? std::max(0.0, std::chrono::duration<double>(
				                               fade.expires_at - std::chrono::steady_clock::now())
				                               .count())
				           : -1.0;
			target = remaining_seconds < 0.0
				         ? 1.0 // no countdown: hold at full and let the removal drive the ebb
				         : std::min(1.0, remaining_seconds / std::max(min_status_fade_seconds,
				                                                     fade.fade_out_seconds));
		}

		// One line for both endings: expiry walks the target down, early removal drops it to 0.
		const double rate_seconds = target > static_cast<double>(fade.level)
			                            ? std::max(min_status_fade_seconds, fade.fade_in_seconds)
			                            : std::max(min_status_fade_seconds, fade.fade_out_seconds);
		const double step = step_seconds / rate_seconds;
		const double level = static_cast<double>(fade.level);
		fade.level = static_cast<float>(std::clamp(
			level + std::clamp(target - level, -step, step), 0.0, 1.0));
		// A dead body shows only what it was sent (spells.md 4.79): a layer that left the set drops at once.
		if (winner == nullptr && (dead || fade.level <= 0.0f))
		{
			fade = status_overlay_fade{}; // ebbed out, or on a corpse, with nothing on the entity: "never had one"
		}
	}

	color in_game_screen::status_tint_of(const status_overlay_fade& fade)
	{
		if (fade.overlay.a == 0 || fade.level <= 0.0f)
		{
			return color{0, 0, 0, 0};
		}
		color tint = fade.overlay;
		tint.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(fade.overlay.a) * fade.level));
		return tint;
	}

	void in_game_screen::status_offsets_of(const status_overlay_fade& fade, int& out_r, int& out_g,
	                                       int& out_b)
	{
		if (fade.level <= 0.0f)
		{
			out_r = 0;
			out_g = 0;
			out_b = 0;
			return;
		}
		// the same arithmetic status_overlay::scaled_offsets does, against the FADE's copy of the triple -
		// the record is gone by the time an ebb finishes, which is exactly why the fade holds its own copy
		const float scale = fade.level * static_cast<float>(fade.overlay.a) / channel_max_float;
		out_r = static_cast<int>(std::lround(static_cast<float>(fade.offset_r) * scale));
		out_g = static_cast<int>(std::lround(static_cast<float>(fade.offset_g) * scale));
		out_b = static_cast<int>(std::lround(static_cast<float>(fade.offset_b) * scale));
	}

	std::uint8_t in_game_screen::status_body_alpha_of(const status_overlay_fade& fade)
	{
		if (fade.body_alpha >= opaque_body_alpha || fade.level <= 0.0f)
		{
			return opaque_body_alpha;
		}
		// Body alpha eases on the colour's ramp, then holds steady (spells.md 4.80).
		const double faded = static_cast<double>(opaque_body_alpha) -
		                     static_cast<double>(opaque_body_alpha - fade.body_alpha) * static_cast<double>(fade.level);
		return static_cast<std::uint8_t>(
			std::lround(std::clamp(faded, 0.0, static_cast<double>(opaque_body_alpha))));
	}

	void in_game_screen::resolve_status_body(draw_item& item, const status_overlay_fade& treatment,
	                                         const status_overlay_fade& veil)
	{
		// THE TREATMENT'S LOOK: colour, model and offsets come from the winning treatment alone - the veil authors
		// no colour, by the definition of its model.
		item.status_tint = status_tint_of(treatment);
		item.status_tint_mode = treatment.model;
		status_offsets_of(treatment, item.status_offset_r, item.status_offset_g, item.status_offset_b);
		// EITHER LAYER CAN TAKE THE SHADOW AWAY. An invisible berserker casts none, exactly as an invisible body
		// does: the shadow is the one part of a character that a translucency cannot fade.
		item.status_casts_shadow = treatment.casts_shadow && veil.casts_shadow;
		// Both layers' alphas multiply into the body's; the veil's share also scales the treatment.
		item.status_veil_alpha = status_body_alpha_of(veil);
		item.status_body_alpha = static_cast<std::uint8_t>(
			(static_cast<int>(status_body_alpha_of(treatment)) * static_cast<int>(item.status_veil_alpha)) /
			static_cast<int>(opaque_body_alpha));
		// THE VEIL'S RIPPLE, grown in on the veil's own level (spells.md 4.80), so it waves a body only as far as the
		// body has dissolved. Level 0 leaves a reach of 0, which is disabled.
		item.status_veil_ripple = veil.ripple;
		item.status_veil_ripple.pixels = veil.ripple.pixels * veil.level;
	}

	//=============================================================================
	// The status key audit: statuses.json and the icon table are keyed by name and cannot see their own typos,
	// so both are checked against the cached status names (a mis-keyed `invisibility` once shipped solid).
	//=============================================================================

	void in_game_screen::audit_status_key_bindings()
	{
		// Wait for the cache: an empty catalogue means not delivered yet.
		if (m_context.content.status_effect_count() == 0)
		{
			return;
		}
		m_status_key_audit_generation = m_context.content.generation();
		int unmatched = 0;
		for (const std::string_view key : m_status_overlays.authored_keys())
		{
			if (!m_context.content.has_status_named(key))
			{
				// Named as inert, not as an error: the record parsed and simply never draws.
				hb::log::warning("statuses: '{}' matches no status in the cache - its body treatment is inert",
				                 key);
				++unmatched;
			}
		}
		for (const std::string_view key : status_icon_bar::bound_status_names())
		{
			if (!m_context.content.has_status_named(key))
			{
				hb::log::warning("status icons: '{}' matches no status in the cache - its binding is inert",
				                 key);
				++unmatched;
			}
		}
		// The clean result is logged too, as proof the audit ran.
		hb::log::info("status keys audited: {} authored treatment(s) + {} icon binding(s) against {} cached "
		              "status(es), {} unmatched",
		              m_status_overlays.authored_keys().size(), status_icon_bar::bound_status_names().size(),
		              m_context.content.status_effect_count(), unmatched);
	}

#ifdef DEF_CLAUDE_TESTING
	void in_game_screen::advance_status_preview(status_overlay_fade& fade, double step_seconds) const
	{
		if (m_agent_preview_overlay == nullptr)
		{
			return;
		}
		// The preview seeds the fade like a winner, minus the countdown: it holds at full.
		fade.overlay = m_agent_preview_overlay->overlay;
		fade.model = m_agent_preview_overlay->model;
		fade.offset_r = m_agent_preview_overlay->offset_r;
		fade.offset_g = m_agent_preview_overlay->offset_g;
		fade.offset_b = m_agent_preview_overlay->offset_b;
		fade.casts_shadow = m_agent_preview_overlay->casts_shadow;
		fade.body_alpha = m_agent_preview_overlay->body_alpha;
		fade.ripple = m_agent_preview_overlay->ripple;
		fade.light = m_agent_preview_overlay->light;
		fade.priority = m_agent_preview_overlay->priority;
		fade.fade_in_seconds = m_agent_preview_overlay->fade_in_seconds;
		fade.fade_out_seconds = m_agent_preview_overlay->fade_out_seconds;
		fade.timed = false;
		// eased at the record's own fade_in, so a preview blooms on exactly as the real status would
		const double rate_seconds = std::max(min_status_fade_seconds, fade.fade_in_seconds);
		const double level = static_cast<double>(fade.level);
		fade.level = static_cast<float>(std::min(1.0, level + step_seconds / rate_seconds));
	}

	bool in_game_screen::agent_preview_status(std::string_view internal_name)
	{
		if (internal_name.empty())
		{
			// RELEASE. The pointer is dropped and nothing else is touched, so the next frame's ordinary
			// advance_status_overlay finds no winner and walks the held colour off at its own fade_out.
			hb::log::info("status preview released (was '{}')",
			              m_agent_preview_status_name.empty() ? "none" : m_agent_preview_status_name);
			m_agent_preview_overlay = nullptr;
			m_agent_preview_status_name.clear();
			return true;
		}
		if (m_phase != phase::entered)
		{
			return false; // no local body on screen to paint
		}
		const status_overlay* authored = m_status_overlays.find(internal_name);
		if (authored == nullptr || !authored->treats_body())
		{
			// No body treatment to preview; reported as a failure rather than a silent no-op.
			return false;
		}
		m_agent_preview_overlay = authored;
		m_agent_preview_status_name.assign(internal_name);
		std::string_view model_name = "alpha";
		switch (authored->model)
		{
		case status_tint_model::additive: model_name = "additive"; break;
		case status_tint_model::replace: model_name = "replace"; break;
		case status_tint_model::composite: model_name = "composite"; break;
		case status_tint_model::translucent: model_name = "translucent"; break;
		case status_tint_model::alpha: break;
		}
		hb::log::info("status preview '{}': {} rgba({},{},{},{}) offset({},{},{}) body_alpha {} shadow {} "
		              "ripple {:.2f} px x{:.2f} over {:.2f} wave(s)",
		              m_agent_preview_status_name, model_name, authored->overlay.r, authored->overlay.g,
		              authored->overlay.b, authored->overlay.a, authored->offset_r, authored->offset_g,
		              authored->offset_b, authored->body_alpha, authored->casts_shadow, authored->ripple.pixels,
		              authored->ripple.speed, authored->ripple.waves);
		return true;
	}
#endif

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
			// Body only: the band itself is cast from the body sprite alone. Art that is off-view has nothing to
			// stamp back (HB-0340: in the list for its shadow alone).
			if (!item.shadow_only)
			{
				stamp_caster_silhouette(target, item, extra_seconds, {}, unshadowed);
			}
		}
	}

	// Whether any caster on screen is claimed by this light; a lamp with nobody under it needs no mask.
	bool in_game_screen::has_shadow_casters(int source) const
	{
		for (const draw_item& item : m_draw_items)
		{
			if (item.shadow_source == source && item.shadow_cast.strength > 0.0f)
			{
				return true;
			}
		}
		return false;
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
			else if (item.object != nullptr)
			{
				const game::object_sheet_cell cell = game::object_sheet_cell_of(item.object->display_id);
				const int anchor_x = origin_x + item.object->tile_x * tile_pixels - object_anchor_offset;
				const int anchor_y = origin_y + item.object->tile_y * tile_pixels - object_anchor_offset;
				m_context.object_shadows.draw(target, shadow, cell.sprite, cell.frame, anchor_x, anchor_y,
				                              item.shadow_cast);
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
			const game::object_sheet_cell cell = game::object_sheet_cell_of(item.object->display_id);
			m_context.object_shadows.draw_silhouette(
				target, cell.sprite, cell.frame,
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
					// white: the shader writes the rows; the tint carries only the coverage
					stamp_caster_silhouette(target, item, extra_seconds, {}, untinted_color);
					target.end_column_depth();
					continue;
				}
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
			stamp_caster_silhouette(target, item, extra_seconds, worn_of(item),
			                        depth_tint_for(row, view_tile_y));
			if (tested)
			{
				target.end_walk_behind();
			}
		}
	}

	int in_game_screen::depth_view_tile_y() const
	{
		return static_cast<int>(std::floor(m_camera.to_world_y(0) / tile_pixels));
	}

	//=============================================================================
	// HB-0340: objects cull by their art rect, measured once per display id; ground items by their tile.
	//=============================================================================

	in_game_screen::object_art_extent in_game_screen::object_art_extent_of(std::uint16_t display_id)
	{
		if (display_id >= m_object_art_extents.size())
		{
			m_object_art_extents.resize(static_cast<std::size_t>(display_id) + 1);
		}
		object_art_extent& extent = m_object_art_extents[display_id];
		if (extent.measured)
		{
			return extent;
		}
		const game::object_sheet_cell cell = game::object_sheet_cell_of(display_id);
		const hb::shared::sprite_sheet::sprite_frame frame =
			m_context.object_sprites[cell.sprite].get_frame(cell.frame);
		if (frame.width == 0 || frame.height == 0)
		{
			// art not loaded yet, or a blank cell: an empty rect never reaches the view, and is measured again
			return extent;
		}
		// the rect the object is drawn at: anchor tile + the frame's own pivot, as draw_world_sprites places it
		extent.left = frame.pivot_x - object_anchor_offset;
		extent.top = frame.pivot_y - object_anchor_offset;
		extent.width = frame.width;
		extent.height = frame.height;
		// the furthest a shadow can fall: every light reins its stretch in at max_stretch per pixel of height
		extent.shadow_reach = object_casts_shadow(display_id)
		                          ? static_cast<int>(std::ceil(light_source::max_stretch * frame.height))
		                          : 0;
		extent.measured = true;
#ifdef DEF_CLAUDE_TESTING
		frame_timing::get().note(frame_mark::art_rect_measures);
#endif
		return extent;
	}

	bool in_game_screen::reaches_view(const rect& area, int margin) const
	{
		if (area.width <= 0 || area.height <= 0)
		{
			return false;
		}
		return area.x + area.width + margin > 0 && area.x - margin < m_camera.view_width()
		       && area.y + area.height + margin > 0 && area.y - margin < m_camera.view_height();
	}

	bool in_game_screen::rects_overlap(const rect& a, const rect& b)
	{
		return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
	}

	//=============================================================================
	// HB-0341 walk-behind depth: a large object's art stays whole; its rows vary per tile column, in a stamp.
	//=============================================================================

	const in_game_screen::object_depth_columns& in_game_screen::depth_columns_of(const map_object& object)
	{
		// the answer for a type not yet derivable (its art is not loaded): the single anchor row, not cached
		static const object_depth_columns single_row{};
		constexpr int key_display_bits = 16; // display ids are u16
		const std::uint64_t key =
			(static_cast<std::uint64_t>(object.gameobject_id) << key_display_bits) | object.display_id;
		if (const auto found = m_object_depth_columns.find(key); found != m_object_depth_columns.end())
		{
			return found->second;
		}
		const object_art_extent extent = object_art_extent_of(object.display_id);
		if (!extent.measured)
		{
			return single_row;
		}
		object_depth_columns columns;
		// the tile columns the art spans, from the anchor tile; columns are world-tile aligned, not art aligned
		const auto tile_column_of = [](int pixel)
		{
			return static_cast<int>(std::floor(static_cast<double>(pixel) / tile_pixels));
		};
		columns.first_dx = tile_column_of(extent.left);
		const int column_count = tile_column_of(extent.left + extent.width - 1) - columns.first_dx + 1;
		const std::span<const game::footprint_offset> footprint =
			m_context.content.object_footprint_of(object.gameobject_id);
		if (column_count > 1 && !footprint.empty())
		{
			if (static_cast<std::size_t>(column_count) > column_depth_max_columns)
			{
				hb::log::warning("walk-behind: gameobject {} art spans {} tile columns, past the shader's {} - it "
				                 "keeps the single anchor row",
				                 object.gameobject_id, column_count, column_depth_max_columns);
			}
			else
			{
				columns.front_dy.resize(static_cast<std::size_t>(column_count));
				for (int column = 0; column < column_count; ++column)
				{
					// the front-most (largest dy) footprint tile in this column; a column with none takes the
					// nearest column's, the nearer-front one on a tie, so an overhang hides rather than shows
					const int dx = columns.first_dx + column;
					int best_distance = std::numeric_limits<int>::max();
					int front = 0;
					for (const game::footprint_offset& tile : footprint)
					{
						const int distance = std::abs(tile.dx - dx);
						if (distance < best_distance || (distance == best_distance && tile.dy > front))
						{
							best_distance = distance;
							front = tile.dy;
						}
					}
					columns.front_dy[static_cast<std::size_t>(column)] = front;
				}
				columns.max_front_dy = *std::ranges::max_element(columns.front_dy);
				// all at the anchor row is exactly the single-row picture: no shader for nothing
				columns.large = std::ranges::any_of(columns.front_dy, [](int dy) { return dy != 0; });
				// SEAM (HB-0341 step 4): a per-type authored override from the client object registry would replace
				// front_dy here, before it is cached. None exists yet; the derived rows are the whole answer.
			}
		}
		const auto inserted = m_object_depth_columns.emplace(key, std::move(columns));
#ifdef DEF_CLAUDE_TESTING
		frame_timing::get().note(frame_mark::row_derivations);
		if (inserted.first->second.large)
		{
			journal_depth_columns(object, inserted.first->second);
		}
#endif
		return inserted.first->second;
	}

	void in_game_screen::collect_walk_behind_occluders()
	{
		m_walk_behind_occluders.clear();
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		for (std::size_t index = 0; index < m_draw_items.size(); ++index)
		{
			draw_item& item = m_draw_items[index];
			if (item.depth_columns == nullptr)
			{
				continue;
			}
			const object_art_extent extent = object_art_extent_of(item.object->display_id);
			item.occluder_index = static_cast<int>(m_walk_behind_occluders.size());
			m_walk_behind_occluders.push_back(walk_behind_occluder{
				index, item.object, item.depth_columns,
				rect{origin_x + item.object->tile_x * tile_pixels + extent.left,
			         origin_y + item.object->tile_y * tile_pixels + extent.top, extent.width, extent.height}});
		}
	}

	void in_game_screen::draw_world_occluders(renderer& target)
	{
		const int view_tile_y = depth_view_tile_y();
		for (const walk_behind_occluder& occluder : m_walk_behind_occluders)
		{
			if (!target.begin_column_depth(object_column_rows(occluder, view_tile_y)))
			{
				return; // an incomplete stamp: m_walk_behind_live stays false, so nothing tests against it
			}
			// white: the shader writes the rows; the tint carries only the coverage
			stamp_caster_silhouette(target, m_draw_items[occluder.item_index], 0.0, {}, untinted_color);
			target.end_column_depth();
		}
		m_walk_behind_live = true;
	}

	column_depth_rows in_game_screen::object_column_rows(const walk_behind_occluder& occluder, int view_tile_y)
	{
		const std::vector<int>& front_dy = occluder.columns->front_dy;
		const std::size_t count = std::min(front_dy.size(), m_column_rows.size());
		for (std::size_t column = 0; column < count; ++column)
		{
			const double row = static_cast<double>(occluder.object->tile_y + front_dy[column]) + depth_tile_center_row;
			m_column_rows[column] = static_cast<float>(depth_row_biased(row, view_tile_y));
		}
		const int first_tile_x = occluder.object->tile_x + occluder.columns->first_dx;
		return column_depth_rows{static_cast<float>(m_camera.origin_x() + first_tile_x * tile_pixels),
		                         static_cast<float>(tile_pixels), std::span<const float>(m_column_rows.data(), count)};
	}

	object_front_rows in_game_screen::front_rows_of(const map_object& object, const object_depth_columns& columns)
	{
		return object_front_rows{object.tile_x + columns.first_dx, object.tile_y,
		                         std::span<const int>(columns.front_dy)};
	}

	void in_game_screen::raise_over_large_objects(std::vector<draw_item>& items)
	{
		for (const draw_item& large : items)
		{
			if (large.depth_columns == nullptr || large.depth_columns->front_dy.empty())
			{
				continue;
			}
			const object_front_rows front = front_rows_of(*large.object, *large.depth_columns);
			// the columns a renderable's art can reach this object from
			const int reach_first = front.first_tile_x - walk_behind_subject_reach_tiles;
			const int reach_last = front.first_tile_x + static_cast<int>(front.front_dy.size()) - 1
			                       + walk_behind_subject_reach_tiles;
			for (draw_item& item : items)
			{
				// only what would draw BEFORE the object (an earlier row, or the same row further west) is moved
				const bool sorts_before = item.tile_y < large.tile_y
				                          || (item.tile_y == large.tile_y && item.tile_x < large.tile_x);
				if (item.object != nullptr || item.draw_band != large.draw_band || !sorts_before
				    || item.tile_x < reach_first || item.tile_x > reach_last || !front.in_front(item.tile_x, item.tile_y))
				{
					continue;
				}
				item.tile_y = large.tile_y;
				item.tile_x = large.tile_x;
			}
		}
	}

	bool in_game_screen::begin_subject_walk_behind(renderer& target, const world_point& foot, int view_tile_y,
	                                               std::size_t item_index, bool bubble)
	{
		if (!m_walk_behind_live)
		{
			return false;
		}
		const double row = foot.y / tile_pixels;
		const rect reach{m_camera.to_screen_x(foot.x) - walk_behind_subject_half_width,
		                 m_camera.to_screen_y(foot.y) - walk_behind_subject_height, 2 * walk_behind_subject_half_width,
		                 walk_behind_subject_height + walk_behind_subject_depth};
		bool tested = false;
		// HB-0342: drawn before every art that can hide it, and the bubble fades each of them over it
		bool under_faded_art = true;
		for (const walk_behind_occluder& occluder : m_walk_behind_occluders)
		{
			// only an object with a column nearer than this character can hide any of it
			const double nearest = static_cast<double>(occluder.object->tile_y + occluder.columns->max_front_dy)
			                       + depth_tile_center_row;
			if (nearest > row && rects_overlap(reach, occluder.art))
			{
				tested = true;
				if (occluder.item_index < item_index || !m_draw_items[occluder.item_index].bubble_fade)
				{
					under_faded_art = false;
				}
			}
		}
		if (!tested)
		{
			return false;
		}
		const bool in_bubble = bubble && m_bubble_amount > 0.0f && rects_overlap(reach, m_bubble_grown);
		const bubble_reveal reveal = !in_bubble        ? bubble_reveal::none
		                             : under_faded_art ? bubble_reveal::whole
		                                               : bubble_reveal::faint;
		const bool opened = target.begin_walk_behind(static_cast<float>(depth_row_biased(row, view_tile_y)), reveal);
		if (opened && in_bubble)
		{
			++m_bubble_revealed;
		}
		return opened;
	}

	double in_game_screen::occluder_column_row(const walk_behind_occluder& occluder, int view_x, int& column) const
	{
		const int first_left = m_camera.origin_x() + (occluder.object->tile_x + occluder.columns->first_dx) * tile_pixels;
		const int count = static_cast<int>(occluder.columns->front_dy.size());
		column = std::clamp(static_cast<int>(std::floor(static_cast<double>(view_x - first_left) / tile_pixels)), 0,
		                    count - 1);
		const int front_dy = occluder.columns->front_dy[static_cast<std::size_t>(column)];
		return static_cast<double>(occluder.object->tile_y + front_dy) + depth_tile_center_row;
	}

	//=============================================================================
	// HB-0342 see-through bubble: around the local player, nearer art fades and hidden characters show faintly.
	//=============================================================================

	bool in_game_screen::object_can_hide(const map_object& object)
	{
		// standing art casts a shadow (objects, trees) or blocks tiles (buildings); a decal or a walk-on does neither
		return object_casts_shadow(object.display_id) || !object.footprint.empty();
	}

	void in_game_screen::prepare_bubble(renderer& target, double extra_seconds)
	{
		m_bubble_hidden = false;
		m_bubble_covered = 0;
		m_bubble_samples = 0;
		m_bubble_faded = 0;
		m_bubble_revealed = 0;
		m_bubble_amount = 0.0f;
		m_bubble_shape = see_through_bubble{};
		m_bubble_body = rect{};
		m_bubble_grown = rect{};
		m_bubble_box_drawn = rect{};
		m_bubble_candidates.clear();
		// a corpse draws under everything, so a dead player gets no bubble
		const auto player = std::ranges::find_if(m_draw_items, [this](const draw_item& item)
		{
			return item.entity == &m_player && item.draw_band == live_draw_band;
		});
		if (!target.bubble_available() || !m_bubble_has_measure || player == m_draw_items.end())
		{
			m_bubble_weight = 0.0; // the fallback draws exactly as before, and a later bubble eases in from nothing
			target.set_bubble(m_bubble_shape);
			return;
		}
		m_bubble_player_item = static_cast<std::size_t>(player - m_draw_items.begin());
		const world_point foot = entity_render_center(m_player, extra_seconds, tile_pixels);
		const int anchor_x = m_camera.to_screen_x(foot.x);
		const int anchor_y = m_camera.to_screen_y(foot.y);
		const auto box_at = [&](const bubble_extent& box)
		{
			const int left = static_cast<int>(std::floor(anchor_x + box.left));
			const int top = static_cast<int>(std::floor(anchor_y + box.top));
			return rect{left, top, static_cast<int>(std::ceil(anchor_x + box.right)) - left,
			            static_cast<int>(std::ceil(anchor_y + box.bottom)) - top};
		};
		// occlusion samples the body as last drawn; the shape follows the eased box
		m_bubble_body = box_at(m_bubble_measured);
		const bubble_extent& eased = m_bubble_has_box ? m_bubble_box : m_bubble_measured;
		m_bubble_amount = bubble_strength * static_cast<float>(m_bubble_weight);
		// centred on the drawn box, the core through its corners; whole to +margin, then eased out to +edge
		const double half_x = (eased.right - eased.left) / 2.0;
		const double half_y = (eased.bottom - eased.top) / 2.0;
		const double centre_x = anchor_x + eased.left + half_x;
		const double centre_y = anchor_y + eased.top + half_y;
		m_bubble_shape = see_through_bubble{static_cast<float>(centre_x),
		                                    static_cast<float>(centre_y),
		                                    static_cast<float>(half_x) * bubble_core_scale,
		                                    static_cast<float>(half_y) * bubble_core_scale,
		                                    bubble_margin_pixels,
		                                    bubble_feather_pixels,
		                                    m_bubble_amount};
		m_bubble_box_drawn = box_at(eased);
		const double reach_x = m_bubble_shape.core_x + bubble_edge_pixels;
		const double reach_y = m_bubble_shape.core_y + bubble_edge_pixels;
		const int grown_left = static_cast<int>(std::floor(centre_x - reach_x));
		const int grown_top = static_cast<int>(std::floor(centre_y - reach_y));
		m_bubble_grown = rect{grown_left, grown_top, static_cast<int>(std::ceil(centre_x + reach_x)) - grown_left,
		                      static_cast<int>(std::ceil(centre_y + reach_y)) - grown_top};
		const double player_row = foot.y / tile_pixels;
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		for (std::size_t index = 0; index < m_draw_items.size(); ++index)
		{
			draw_item& item = m_draw_items[index];
			if (item.object == nullptr || item.shadow_only || !object_can_hide(*item.object))
			{
				continue;
			}
			const bool after = index > m_bubble_player_item;
			if (!after)
			{
				// drawn before the player: only a large object's nearer column can hide it, and only while the
				// walk-behind test is live this frame (without it the player simply draws over the object)
				if (item.occluder_index < 0 || !m_walk_behind_live)
				{
					continue;
				}
				const walk_behind_occluder& occluder =
					m_walk_behind_occluders[static_cast<std::size_t>(item.occluder_index)];
				const double nearest = static_cast<double>(occluder.object->tile_y + occluder.columns->max_front_dy)
				                       + depth_tile_center_row;
				if (nearest <= player_row)
				{
					continue;
				}
			}
			const object_art_extent extent = object_art_extent_of(item.object->display_id);
			const rect art{origin_x + item.object->tile_x * tile_pixels + extent.left,
			               origin_y + item.object->tile_y * tile_pixels + extent.top, extent.width, extent.height};
			if (!rects_overlap(art, m_bubble_grown))
			{
				continue;
			}
			item.bubble_fade = true;
			if (rects_overlap(art, m_bubble_body))
			{
				m_bubble_candidates.push_back(bubble_candidate{&item, art, after});
			}
		}
		// the body's own solid pixels on a coarse grid, each tested against every art that overlaps the body
		if (!m_bubble_candidates.empty())
		{
			for (int y = m_bubble_body.y; y < m_bubble_body.y + m_bubble_body.height; y += bubble_sample_step)
			{
				for (int x = m_bubble_body.x; x < m_bubble_body.x + m_bubble_body.width; x += bubble_sample_step)
				{
					if (!m_hitmask.hit_test(m_player, true, x - anchor_x, y - anchor_y, 0))
					{
						continue;
					}
					++m_bubble_samples;
					if (std::ranges::any_of(m_bubble_candidates, [&](const bubble_candidate& candidate)
					    {
						    return bubble_point_hidden(candidate, x, y, player_row);
					    }))
					{
						++m_bubble_covered;
					}
				}
			}
		}
		m_bubble_hidden = m_bubble_covered >= bubble_min_covered_samples;
		target.set_bubble(m_bubble_shape);
	}

	bool in_game_screen::bubble_point_hidden(const bubble_candidate& candidate, int view_x, int view_y,
	                                         double player_row) const
	{
		if (!candidate.art.contains(view_x, view_y))
		{
			return false;
		}
		const map_object& object = *candidate.item->object;
		const game::object_sheet_cell cell = game::object_sheet_cell_of(object.display_id);
		const std::uint8_t alpha = m_context.object_shadows.alpha_at(cell.sprite, cell.frame,
		                                                             view_x - candidate.art.x, view_y - candidate.art.y);
		if (alpha < bubble_cover_alpha)
		{
			return false;
		}
		if (candidate.after)
		{
			return true; // it draws over the player wherever it is opaque
		}
		// drawn before the player: hidden only under a column nearer than it, as the walk-behind test decides
		int column = 0;
		const walk_behind_occluder& occluder =
			m_walk_behind_occluders[static_cast<std::size_t>(candidate.item->occluder_index)];
		return occluder_column_row(occluder, view_x, column) > player_row;
	}

	void in_game_screen::advance_bubble(double step_seconds)
	{
		if (m_bubble_has_measure)
		{
			if (!m_bubble_has_box)
			{
				m_bubble_box = m_bubble_measured;
				m_bubble_has_box = true;
			}
			else
			{
				// exponential follow: the same pace whatever the frame rate
				const double follow = 1.0 - std::exp(-step_seconds / bubble_box_smoothing_seconds);
				m_bubble_box.left += (m_bubble_measured.left - m_bubble_box.left) * follow;
				m_bubble_box.top += (m_bubble_measured.top - m_bubble_box.top) * follow;
				m_bubble_box.right += (m_bubble_measured.right - m_bubble_box.right) * follow;
				m_bubble_box.bottom += (m_bubble_measured.bottom - m_bubble_box.bottom) * follow;
			}
		}
		// linear in and out over the ease time
		const double goal = m_bubble_hidden ? 1.0 : 0.0;
		const double step = step_seconds / bubble_ease_seconds;
		m_bubble_weight = goal > m_bubble_weight ? std::min(goal, m_bubble_weight + step)
		                                         : std::max(goal, m_bubble_weight - step);
	}

#ifdef DEF_CLAUDE_TESTING
	const in_game_screen::walk_behind_occluder* in_game_screen::occluder_in_front(int view_x, int view_y, double row,
	                                                                              int& column) const
	{
		// back to front in reverse: the last drawn holds the pixel
		for (auto it = m_walk_behind_occluders.rbegin(); it != m_walk_behind_occluders.rend(); ++it)
		{
			if (!it->art.contains(view_x, view_y))
			{
				continue;
			}
			int at = 0;
			if (occluder_column_row(*it, view_x, at) > row)
			{
				column = at;
				return &*it;
			}
		}
		return nullptr;
	}

	void in_game_screen::journal_depth_columns(const map_object& object, const object_depth_columns& columns)
	{
		journal_record(journal_channel::state_map, "walk_behind_columns", [&](journal_fields& fields)
		{
			std::string rows;
			for (const int dy : columns.front_dy)
			{
				rows += rows.empty() ? std::to_string(dy) : "," + std::to_string(dy);
			}
			fields.add("gameobject", object.gameobject_id)
				.add("display", object.display_id)
				.add("first_dx", columns.first_dx)
				.add("columns", columns.front_dy.size())
				.add("front_dy", rows);
		});
	}

	void in_game_screen::journal_walk_behind(double extra_seconds)
	{
		const world_point foot = entity_render_center(m_player, extra_seconds, tile_pixels);
		const double row = foot.y / tile_pixels;
		// a point inside the body, half a tile above the feet, is what a wall in front would cover first
		const int view_x = m_camera.to_screen_x(foot.x);
		const int view_y = m_camera.to_screen_y(foot.y) - tile_pixels / 2;
		int column = 0;
		const walk_behind_occluder* front =
			m_walk_behind_live ? occluder_in_front(view_x, view_y, row, column) : nullptr;
		const std::uint64_t key = front != nullptr ? pack_tile(front->object->tile_x, front->object->tile_y)
		                                           : no_walk_behind_object;
		if (key == m_walk_behind_journaled)
		{
			return;
		}
		m_walk_behind_journaled = key;
		journal_record(journal_channel::state_player, "walk_behind_changed", [&](journal_fields& fields)
		{
			fields.add("behind", front != nullptr).add("player_row", row).add("live", m_walk_behind_live);
			if (front != nullptr)
			{
				fields.add("anchor_x", front->object->tile_x)
					.add("anchor_y", front->object->tile_y)
					.add("gameobject", front->object->gameobject_id)
					.add("display", front->object->display_id)
					.add("column", column)
					.add("column_row", static_cast<double>(front->object->tile_y
					                                       + front->columns->front_dy[static_cast<std::size_t>(column)])
					                       + depth_tile_center_row);
			}
		});
	}

	std::string in_game_screen::walk_behind_probe(int logical_x, int logical_y) const
	{
		// the world-view pixel under the point, by the same mapping the click-to-move picker uses
		int view_x = logical_x;
		int view_y = logical_y;
		m_context.target.map_ui_to_world(view_x, view_y, view_x, view_y);
		view_x = static_cast<int>(std::lround(view_x * m_camera_zoom));
		view_y = static_cast<int>(std::lround(view_y * m_camera_zoom));
		const double player_row = entity_render_center(m_player, 0.0, tile_pixels).y / tile_pixels;
		const int view_tile_y = depth_view_tile_y();
		nlohmann::json walk = {{"available", m_context.target.walk_behind_available()},
		                       {"live", m_walk_behind_live},
		                       {"occluders", m_walk_behind_occluders.size()},
		                       {"pixel", {view_x, view_y}},
		                       {"player_row", player_row}};
		// THE GPU's answer: the occluder stamp read back at this pixel, decoded as the test shader decodes it
		color stamped{0, 0, 0, 0};
		// only a stamp drawn this frame: an older one describes a view long gone, and the readback stalls the GPU for
		// ~20 ms in Debug on every probe (HB-0349)
		if (m_walk_behind_live && m_context.target.debug_read_occluder(view_x, view_y, stamped) && stamped.a > 0)
		{
			const double coverage = stamped.a / static_cast<double>(depth_channel_max);
			const double red = stamped.r / static_cast<double>(depth_channel_max);
			const double green = stamped.g / static_cast<double>(depth_channel_max);
			const double biased = red / coverage * depth_channel_max + green / coverage;
			const double stamped_row = biased + view_tile_y - depth_tile_bias;
			walk["stamp"] = {{"coverage", coverage},
			                 {"row", stamped_row},
			                 {"hides_player", coverage >= walk_behind_coverage_cut && stamped_row > player_row}};
		}
		else
		{
			walk["stamp"] = nullptr; // nothing large here, or no stamp this frame
		}
		// HB-0355: where the local player sorts - its draw key, and every large object drawn after it (whose art covers
		// it whole, untested)
		const auto player_item = std::ranges::find_if(m_draw_items, [this](const draw_item& item)
		                                              { return item.entity == &m_player; });
		if (player_item != m_draw_items.end())
		{
			const auto player_index = static_cast<std::size_t>(player_item - m_draw_items.begin());
			nlohmann::json covering = nlohmann::json::array();
			for (const walk_behind_occluder& occluder : m_walk_behind_occluders)
			{
				if (occluder.item_index > player_index)
				{
					covering.push_back({occluder.object->tile_x, occluder.object->tile_y});
				}
			}
			walk["player_sort"] = {{"tile", {m_player.tile_x(), m_player.tile_y()}},
			                       {"key", {player_item->tile_y, player_item->tile_x}},
			                       {"index", player_index},
			                       {"large_drawn_after", covering}};
		}
		// The CPU's account of the same pixel: which large object's column, by art rect (not coverage).
		int column = 0;
		if (const walk_behind_occluder* front =
		        occluder_in_front(view_x, view_y, std::numeric_limits<double>::lowest(), column);
		    front != nullptr)
		{
			const int front_dy = front->columns->front_dy[static_cast<std::size_t>(column)];
			walk["column"] = {{"anchor", {front->object->tile_x, front->object->tile_y}},
			                  {"gameobject", front->object->gameobject_id},
			                  {"display", front->object->display_id},
			                  {"first_dx", front->columns->first_dx},
			                  {"index", column},
			                  {"front_dy", front_dy},
			                  {"row", static_cast<double>(front->object->tile_y + front_dy) + depth_tile_center_row}};
		}
		return walk.dump();
	}

	std::string in_game_screen::bubble_probe() const
	{
		nlohmann::json bubble = {{"available", m_context.target.bubble_available()},
		                         {"active", m_bubble_amount > 0.0f},
		                         {"hidden", m_bubble_hidden},
		                         {"weight", m_bubble_weight},
		                         {"strength", bubble_strength},
		                         {"amount", m_bubble_amount},
		                         {"margin", bubble_margin_pixels},
		                         {"feather", bubble_feather_pixels},
		                         {"edge", bubble_edge_pixels},
		                         {"samples", m_bubble_samples},
		                         {"covered", m_bubble_covered},
		                         {"faded", m_bubble_faded},
		                         {"revealed", m_bubble_revealed}};
		// view pixels: the eased drawn box, the ellipse centred on it (the core's semi-axes, where the whole fade ends,
		// where the feather ends), the grown bounds, and the body box occlusion sampled
		bubble["box"] = {m_bubble_box_drawn.x, m_bubble_box_drawn.y, m_bubble_box_drawn.x + m_bubble_box_drawn.width,
		                 m_bubble_box_drawn.y + m_bubble_box_drawn.height};
		bubble["centre"] = {m_bubble_shape.centre_x, m_bubble_shape.centre_y};
		bubble["core"] = {m_bubble_shape.core_x, m_bubble_shape.core_y};
		bubble["whole"] = {m_bubble_shape.core_x + bubble_margin_pixels, m_bubble_shape.core_y + bubble_margin_pixels};
		bubble["outer"] = {m_bubble_shape.core_x + bubble_edge_pixels, m_bubble_shape.core_y + bubble_edge_pixels};
		bubble["grown"] = {m_bubble_grown.x, m_bubble_grown.y, m_bubble_grown.x + m_bubble_grown.width,
		                   m_bubble_grown.y + m_bubble_grown.height};
		bubble["body"] = {m_bubble_body.x, m_bubble_body.y, m_bubble_body.x + m_bubble_body.width,
		                  m_bubble_body.y + m_bubble_body.height};
		return bubble.dump();
	}

	void in_game_screen::journal_bubble()
	{
		const bubble_journal_key key{m_bubble_amount > 0.0f, m_bubble_hidden, m_bubble_faded};
		if (key == m_bubble_journaled)
		{
			return;
		}
		m_bubble_journaled = key;
		journal_record(journal_channel::render_bubble, "bubble_changed", [&](journal_fields& fields)
		{
			fields.add("active", key.active)
				.add("hidden", key.hidden)
				.add("faded", key.faded)
				.add("weight", m_bubble_weight)
				.add("amount", static_cast<double>(m_bubble_amount))
				.add("covered", m_bubble_covered)
				.add("samples", m_bubble_samples)
				.add("revealed", m_bubble_revealed)
				.add("centre_x", static_cast<double>(m_bubble_shape.centre_x))
				.add("centre_y", static_cast<double>(m_bubble_shape.centre_y))
				.add("core_x", static_cast<double>(m_bubble_shape.core_x))
				.add("core_y", static_cast<double>(m_bubble_shape.core_y));
		});
	}

	void in_game_screen::agent_pivots_reloaded()
	{
		// everything measured from the old pivots; the next frame re-measures on sight
		m_object_art_extents.clear();
		m_object_depth_columns.clear();
		m_walk_behind_occluders.clear();
		m_draw_items.clear();
	}
#endif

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
			if (item.aura_index >= 0)
			{
				// a status aura at the ground layer, under the entity that owns it (see draw_status_aura)
				draw_status_aura(target, item, extra_seconds);
			}
			else if (item.effect_index >= 0)
			{
				// a live effect-preview instance at its depth slot: the additive/alpha/none glow over the world
				const auto effect = static_cast<std::size_t>(item.effect_index);
				m_effects.draw_world_sprite(effect, target, m_camera);
			}
			else if (item.spell_index >= 0)
			{
				// a spell projectile in flight, or its impact burst
				const auto spell = static_cast<std::size_t>(item.spell_index);
				m_spells.draw_world_sprite(spell, target, m_camera);
			}
			else if (item.streak_index >= 0)
			{
				// a falling rain streak at its depth slot: the weather draws it (unchanged look), now
				// interleaved with the world by the tile it lands on instead of all under the objects
				m_weather.draw_falling_streak(target, static_cast<std::size_t>(item.streak_index));
			}
			else if (item.ground != nullptr)
			{
				// an item lying on the tile: its ground icon (item_atlases sprite 0), faded for non-owners during
				// the owner-protection window. Anchored at the tile pixel; the frame's own pivot positions it.
				const ground_item& gi = *item.ground;
				const item_catalog::item_display* disp = item_catalog::get(gi.display_id);
				const item_catalog::gendered_view* view = disp != nullptr ? disp->view_for(0) : nullptr;
				if (view != nullptr && view->ground_frame >= 0)
				{
					sprite& ground_icons = m_context.item_atlases[item_catalog::ground_atlas_sprite];
					const auto frame = static_cast<std::size_t>(view->ground_frame);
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
				const game::object_sheet_cell cell = game::object_sheet_cell_of(item.object->display_id);
				// anchor like the original (tile screen pixel); the sprite's own per-frame pivot is added in draw
				// (the object's ground shadow is already down - PASS 1 laid the whole shadow field first)
				const int anchor_x = origin_x + item.object->tile_x * tile_pixels - object_anchor_offset;
				const int anchor_y = origin_y + item.object->tile_y * tile_pixels - object_anchor_offset;
				sprite& art = m_context.object_sprites[cell.sprite];
				const bool hovered = item.object == hovered_object;
				// HB-0342: the art's own draws through the bubble fade; the fireflies (untextured fills) never are
				const auto draw_faded = [&](const auto& draw_art)
				{
					const bool faded = item.bubble_fade && m_bubble_amount > 0.0f && target.begin_bubble_fade();
					draw_art();
					if (faded)
					{
						++m_bubble_faded;
						target.end_bubble_fade();
					}
				};
				// the plain static draw, plus the additive brightening pass over it while hovered
				const auto draw_static_art = [&]()
				{
					art.draw(target, cell.frame, anchor_x, anchor_y);
					if (hovered)
					{
						art.draw_tinted_additive(target, cell.frame, anchor_x, anchor_y,
						                         ui_colors::object_hover_brighten);
					}
				};
				if (object_is_tree(item.object->display_id))
				{
					// trees live: the canopy sways (trunk pinned) and fireflies circle the crown - the
					// far half of each orbit draws UNDER the art here, the near half OVER it below
					const hb::shared::sprite_sheet::sprite_frame frame = art.get_frame(cell.frame);
					const double time = m_ambient_life_seconds + extra_seconds;
					const double tree_phase = item.object->tile_x * tree_phase_per_tile_x
					    + item.object->tile_y * tree_phase_per_tile_y;
					const float art_left = static_cast<float>(anchor_x + frame.pivot_x);
					const float art_top = static_cast<float>(anchor_y + frame.pivot_y);
					const int bug_count = fireflies::count_for(frame.width);
					const auto draw_bug_pass = [&](bool front_pass)
					{
						for (int bug = 0; bug < bug_count; ++bug)
						{
							const fireflies::spot head = fireflies::evaluate(tree_phase, bug, time,
							                                                 frame.width, frame.height);
							if (head.in_front != front_pass)
							{
								continue;
							}
							draw_firefly(target, art_left, art_top, tree_phase, bug, time, frame, head);
						}
					};
					draw_bug_pass(false); // the far side of the orbits, behind the branches
					draw_faded([&]()
					{
						if (m_context.graphics.tree_sway)
						{
							draw_swaying_tree(target, art, cell.frame, frame, art_left, art_top, time, tree_phase,
							                  untinted_color, tint_blend::alpha);
							if (hovered)
							{
								// the same bands at the same offsets, so the brightening sways with the canopy
								draw_swaying_tree(target, art, cell.frame, frame, art_left, art_top, time,
								                  tree_phase, ui_colors::object_hover_brighten,
								                  tint_blend::additive);
							}
						}
						else
						{
							draw_static_art(); // sway disabled (Graphics toggle): the tree draws as plain static art
						}
					});
					draw_bug_pass(true); // the near side (and any bug lifted above the crown)
				}
				else
				{
					draw_faded(draw_static_art);
				}
				// HB-0355: the teleport smoke this object is level with or behind, over it, before anything nearer
				if (item.occluder_index >= 0)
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
				// dash afterimage: draw the captured trail additively just UNDER the player, oldest faintest,
				// so a fading glow follows the lunge in (then the solid player draws on top)
				if (item.entity == &m_player && !m_ghost_trail.empty())
				{
					const std::size_t count = m_ghost_trail.size();
					for (std::size_t i = 0; i < count; ++i)
					{
						const ghost_sample& g = m_ghost_trail[i];
						// rank gradient: BRIGHTEST at the launch end (oldest, i = 0), lightest toward the player
						// (newest). As the trail collapses oldest-first, the bright launch burst snaps inward.
						const double rank = count > 1 ? static_cast<double>(i) / static_cast<double>(count - 1)
						                              : 0.0;
						const double intensity = 1.0 - (1.0 - ghost_min_alpha_fraction) * rank;
						const auto alpha = static_cast<std::uint8_t>(std::lround(ghost_base_alpha * intensity));
						if (alpha == 0)
						{
							continue;
						}
						m_context.entities.draw_ghost(m_player.look(), g.action, g.frame,
						                              m_camera.to_screen_x(g.world_x),
						                              m_camera.to_screen_y(g.world_y), alpha);
					}
				}
				// A retired corpse fades out with its gear, through the same passes as the living body.
				const std::uint8_t corpse_alpha = corpse_alpha_of(item.fade_elapsed);
				// Status translucency multiplies with the corpse fade (spells.md 4.50 item 20), so the two compose.
				const std::uint8_t alpha = static_cast<std::uint8_t>(
					(static_cast<int>(corpse_alpha) * static_cast<int>(item.status_body_alpha)) /
					entity_opaque_alpha);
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
				const auto draw_body_at = [&](const int body_x)
				{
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
				};
				// HB-0341: every layer of the body below is hidden where a large object's nearer column covers it. A
				// corpse is exempt: its band draws before every object, so the art already covers it wherever it is.
				const std::size_t item_index = static_cast<std::size_t>(&item - m_draw_items.data());
				const bool walk_tested = item.draw_band != corpse_draw_band
				                         && begin_subject_walk_behind(target, center, view_tile_y, item_index, true);
				// HB-0342: the local player's layers measure the bubble's box (gear and overlays included)
				const bool measure_bubble = item.entity == &m_player && item.draw_band == live_draw_band;
				if (measure_bubble)
				{
					target.begin_draw_bounds();
				}
				// The ripple, only where the veil carries one and the Graphics toggle allows it (spells.md 4.80).
				if (m_context.graphics.invisibility_ripple && item.status_veil_ripple.enabled())
				{
					const band_sway ripple_shape{item.status_veil_ripple.pixels, body_ripple_pin_exponent,
					                             item.status_veil_ripple.speed, item.status_veil_ripple.waves};
					// measured off the current animation frame, as the statics are, with the same one-tile floor for
					// art the hit masks cannot resolve
					const double body_height = std::max(
						static_cast<double>(tile_pixels),
						-static_cast<double>(m_hitmask.silhouette_top(*item.entity, !item.is_creature)));
					draw_body_in_bands(target, ripple_shape, screen_x, screen_y, body_height,
					                   m_ambient_life_seconds + extra_seconds,
					                   static_cast<double>(item.entity->id()) * body_ripple_phase_per_id, draw_body_at);
				}
				else
				{
					draw_body_at(screen_x);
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
					target.end_walk_behind();
				}
			}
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

	std::vector<equipped_visual> in_game_screen::build_worn(std::span<const panel_item> equipped) const
	{
		std::vector<equipped_visual> worn;
		worn.reserve(equipped.size());
		for (const panel_item& eq : equipped)
		{
			const item_catalog::item_display* display = item_catalog::get(eq.display_id);
			if (display != nullptr && !display->model.empty())
			{
				worn.push_back(equipped_visual{display->model, eq.equip_position});
			}
		}
		return worn;
	}

	void in_game_screen::draw_player_equipment(const game::entity& subject, std::span<const equipped_visual> worn,
	                                           int x, int y, std::uint8_t alpha, const color* self_composite)
	{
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
	                                                 std::span<const equipped_visual> worn, int x, int y,
	                                                 std::uint8_t alpha, const color* self_composite)
	{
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

	void in_game_screen::register_dialogs()
	{
		// the registry is the explicit gate: only these ids can ever be opened, and each factory is the single
		// place an instance is built + wired. Registered once per screen entry, before any open().
		m_dialogs.register_dialog(dialog_id::inventory, [this]() { return make_inventory_dialog(); });
		m_dialogs.register_dialog(dialog_id::character_sheet, [this]() { return make_character_sheet_dialog(); });
		m_dialogs.register_dialog(dialog_id::minimap, [this]() { return make_minimap_dialog(); });
		m_dialogs.register_dialog(dialog_id::big_map, [this]() { return make_big_map_dialog(); });
		m_dialogs.register_dialog(dialog_id::settings, [this]()
		                          {
			                          auto settings = std::make_unique<settings_dialog>(m_context);
			                          // the System-tab session actions: Switch Character returns to character select
			                          // (still signed in), Logout returns to the main menu. Both drop the world link.
			                          settings->set_session_actions([this]() { switch_character(); },
			                                                         [this]() { leave_to_menu(); });
			                          return settings;
		                          });
		// "You have died" window: opened when the local player is killed, closed when the revive warp lands. Its
		// Revive button asks the server to revive us at the home-town spawn.
		m_dialogs.register_dialog(dialog_id::revive, [this]()
		                          { return std::make_unique<revive_dialog>([this]() { revive_character(); }); });
		// The dead player's Yes/No on a resurrection offer; closed by its answer, its lapse or the revive warp.
		m_dialogs.register_dialog(dialog_id::resurrect_offer, [this]()
		                          { return std::make_unique<resurrect_offer_dialog>(
		                                [this](bool accept) { send_resurrect_answer(accept); }); });
		// the Level-Up window: opened from the Character sheet, submits a staged stat-point batch to the server.
		m_dialogs.register_dialog(dialog_id::stat_allocate, [this]() { return make_stat_allocate_dialog(); });
		// the Shop window: opened by the server's shop_open (.claude/design/plans/completed/shop-dialog.md); its tabs follow the
		// shop's capability flags and every action routes back over the wire.
		m_dialogs.register_dialog(dialog_id::shop, [this]() { return make_shop_dialog(); });
		m_dialogs.register_dialog(dialog_id::spell_book, [this]() { return make_spell_book_dialog(); });
		// the Mailbox: opened by the server's object_dialog_open; Close and Escape ask the server to end it
		m_dialogs.register_dialog(dialog_id::mailbox, [this]() { return make_mailbox_dialog(); });
		// data/spells.json (effects.hba) -> casting, parsed once per session; a failure empties the catalogue and
		// is reported. Effects and lightmaps load on the loading screen, never at map entry (user ruling).
		m_spells.load(m_context.archives, m_context.world.spells);
		m_spells.preload(m_context.target, m_context.archives); // load the effects the spells compose, up front
		// data/statuses.json (the same archive): the colour each status casts over the entity carrying it.
		// Nothing to preload - the overlay reuses the silhouette bakes the depth stamp already keeps warm.
		if (!m_context.world.statuses_loaded)
		{
			m_context.world.statuses_loaded = true;
			static_cast<void>(m_status_overlays.load(m_context.archives));
		}
		// general.hba -> the status icon row above the action bar. A failure leaves the row drawing nothing
		// (it warns for itself), which costs the icons but never the screen.
		static_cast<void>(m_status_icons.load());
		// A cast's sounds play at their world point; the spell layer decides when, the screen owns the mixer.
		spell_player::sound_hooks spell_sounds;
		spell_sounds.play = [this](std::string_view sound_id, double world_x, double world_y,
		                           spell_player::sound_overlap overlap)
		{
			const voice_cap_policy cap_policy = overlap == spell_player::sound_overlap::restart_oldest_at_cap
			                                        ? voice_cap_policy::restart_oldest
			                                        : voice_cap_policy::refuse_newest;
			m_context.audio.play(sound_id, world_x, world_y, no_sound_source, cap_policy);
		};
		spell_sounds.start_loop = [this](std::string_view sound_id, double world_x, double world_y)
		{ return static_cast<spell_player::sound_loop>(m_context.audio.play_loop(sound_id, world_x, world_y)); };
		spell_sounds.move_loop = [this](spell_player::sound_loop loop, double world_x, double world_y)
		{ m_context.audio.set_voice_position(static_cast<voice_handle>(loop), world_x, world_y); };
		spell_sounds.stop_loop = [this](spell_player::sound_loop loop)
		{ m_context.audio.stop(static_cast<voice_handle>(loop)); };
		m_spells.set_sound_hooks(std::move(spell_sounds));
		m_dialogs.register_dialog(dialog_id::entering, [this]()
		                          { return std::make_unique<entering_dialog>([this]() { switch_character(); }); });
		m_dialogs.register_dialog(dialog_id::connection_lost, [this]()
		                          { return std::make_unique<connection_lost_dialog>([this]() { leave_to_menu(); }); });
		m_dialogs.register_dialog(dialog_id::drop_confirm, [this]()
		                          { return std::make_unique<drop_confirm_dialog>(
		                                [this](bool confirmed, bool dont_ask) { on_drop_confirm(confirmed, dont_ask); }); });
		// one amount-picker instance serves every use (drop / sell / future transfers); each open sets its own
		// result callback via set_on_result, so there is no need for a second registration or dialog_id.
		m_dialogs.register_dialog(dialog_id::quantity, [this]()
		                          { return std::make_unique<quantity_dialog>(m_context.dialog_font_regular); });
		// the world is the fallback drop target: a drop on no dialog lands on the player's tile (a future seam).
		m_dialogs.broker().set_world_drop_handler(
			[this](const drag_payload& payload) { return drop_item_on_player_tile(payload); });
	}

	std::unique_ptr<dialog> in_game_screen::make_inventory_dialog()
	{
		auto inv = std::make_unique<inventory_dialog>();
		inv->set_wearer_sex(m_player.look().sex);
		// Drag moves and double-click equips; the move applies optimistically so the icon does not snap back.
		inv->set_move_handler([this](std::uint64_t guid, int x, int y, int z)
		                      {
			                      if (m_player_dead)
			                      {
				                      return; // no rearranging the bag while dead: skip the optimistic move so the
				                              // next frame's set_items snaps the icon back (the server rejects it too)
			                      }
			                      for (panel_item& owned : m_owned_items)
			                      {
				                      if (owned.guid == guid)
				                      {
					                      owned.pos_x = x;
					                      owned.pos_y = y;
					                      owned.pos_z = z;
					                      break;
				                      }
			                      }
			                      send_inventory_move(guid, x, y, z);
		                      });
		inv->set_equip_handler([this](std::uint64_t guid) { send_equip(guid); });
		// double-clicking a consumable uses it (drink a potion -> heal); the server runs the effect + consumes it.
		inv->set_use_handler([this](std::uint64_t guid) { send_use_item(guid); });
		// the bag is a drop target too: dropping a WORN item (dragged off the Character doll) here unequips it.
		inv->set_unequip_handler([this](std::uint64_t guid) { send_unequip(guid); });
		return inv;
	}

	std::unique_ptr<dialog> in_game_screen::make_character_sheet_dialog()
	{
		auto sheet = std::make_unique<character_sheet_dialog>();
		// taking a worn item off (double-click a slot, or drag it to the bag) sends an unequip; dragging a bag
		// item onto the window equips it; the live look / items / banner / stats are fed each frame from update().
		sheet->set_unequip_handler([this](std::uint64_t guid) { send_unequip(guid); });
		sheet->set_equip_handler([this](std::uint64_t guid) { send_equip(guid); });
		// the Level-Up button opens the allocate window (the manager mints + wires it via its factory)
		sheet->set_level_up_handler([this]() { m_dialogs.open(dialog_id::stat_allocate); });
		// persist the two stat-column category selections across close/open (the dialog is recreated each open): seed
		// it with the last choice and record every switch back onto the screen.
		sheet->set_selected_categories(m_sheet_cat_left, m_sheet_cat_right);
		sheet->set_category_change_handler([this](int left, int right)
		                                   { m_sheet_cat_left = left; m_sheet_cat_right = right; });
		sheet->center_in(m_context.target.ui_width(), ui_view_height);
		return sheet;
	}

	std::unique_ptr<dialog> in_game_screen::make_stat_allocate_dialog()
	{
		auto allocate = std::make_unique<stat_allocate_dialog>();
		// Apply submits the staged per-stat batch; the server validates + recomputes + re-sends the truth (stats_updated).
		allocate->set_apply_handler([this](const std::array<int, hb::shared::net::character_stat_count>& deltas)
		                            { send_allocate_stats(deltas); });
		return allocate;
	}

	spell_book_entry in_game_screen::make_spell_book_entry(const hb::shared::net::spell_cache_row& row) const
	{
		// One book row from its cache row: every figure is the server's, for both the own and the study book.
		const int player_int = m_stats.attributes[stat_intelligence_index];
		const int player_spirit = m_stats.attributes[stat_spirit_index];
		spell_book_entry entry;
		// `id` is the INTERNAL name: the loc_spell entity ('spell.<name>.name') and the raw fallback the
		// house rule shows until that string arrives. display_id is the separate art key.
		entry.id = row.spell_name;
		entry.display_id = row.display_id;
		entry.spell_id = row.id;
		entry.circle = static_cast<int>(row.circle);
		entry.mana = static_cast<int>(row.mana_cost);
		entry.required_int = static_cast<int>(row.required_int);
		entry.required_spirit = static_cast<int>(row.required_spirit);
		entry.element = static_cast<hb::shared::game::damage_element>(row.element);
		// Castability is derived, never stored (4.17), and display only; INT is reported before SPI.
		entry.lock = spell_text::spell_lock::none;
		if (player_int < static_cast<int>(row.required_int))
		{
			entry.lock = spell_text::spell_lock::insufficient_int;
		}
		else if (player_spirit < static_cast<int>(row.required_spirit))
		{
			entry.lock = spell_text::spell_lock::insufficient_spirit;
		}
		// The client supplies the placeholder values: each band is scaled by this character's stats (spells.md 4.74)
		// via the server's own shared functions; a band binds only when its computed max is above 0.
		const std::span<const int, game::primary_stat_count> stats(m_stats.attributes);
		const auto stat_for = [&stats](const game::magnitude_band& band)
		{ return game::primary_stat_of(band.scale_stat, stats); };
		const auto bind_range = [&entry](std::string_view min_token, std::string_view max_token,
		                                 game::magnitude_range range)
		{
			if (range.max > 0)
			{
				entry.description_values.emplace_back(min_token, std::to_string(range.min));
				entry.description_values.emplace_back(max_token, std::to_string(range.max));
			}
		};
		const auto bind_duration = [&entry](std::string_view token, int milliseconds)
		{
			if (milliseconds > 0)
			{
				entry.description_values.emplace_back(token, spell_text::duration_text(milliseconds));
			}
		};
		// The spell's own set: its headline band (per cast) and its first status rider.
		bind_range("damage_min", "damage_max",
		           game::scaled_band(row.tooltip_magnitude, stat_for(row.tooltip_magnitude)));
		bind_duration("status_duration", row.tooltip_status_ms);
		bind_range("status_tick_min", "status_tick_max",
		           game::status_tick_range(row.tooltip_status_tick, stat_for(row.tooltip_status_tick)));
		// The ground field's bands use their own tokens, per tick; the cadence never rides the wire.
		bind_duration("field_duration", static_cast<int>(row.tooltip_field_duration_ms));
		bind_range("field_damage_min", "field_damage_max",
		           game::scaled_band(row.tooltip_field_magnitude, stat_for(row.tooltip_field_magnitude)));
		bind_duration("field_status_duration", row.tooltip_field_status_ms);
		bind_range("field_status_tick_min", "field_status_tick_max",
		           game::status_tick_range(row.tooltip_field_status_tick, stat_for(row.tooltip_field_status_tick)));
		return entry;
	}

	bool in_game_screen::precedes_in_book(const spell_book_entry& a, const spell_book_entry& b)
	{
		return a.circle != b.circle ? a.circle < b.circle : a.spell_id < b.spell_id;
	}

	std::vector<spell_book_entry> in_game_screen::build_spell_book_rows() const
	{
		// THE PLAYER'S ROWS. A spell reaches the book by being learned (the spell_learned burst at world entry, plus
		// later acquisitions); make_spell_book_entry turns each into a row from the server's own numbers.
		std::vector<spell_book_entry> rows;
		for (const std::uint16_t spell_id : m_learned_spells)
		{
			const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(spell_id);
			if (row == nullptr)
			{
				continue; // learned, but the cache has not delivered its definition - draw nothing rather than a guess
			}
			rows.push_back(make_spell_book_entry(*row));
		}
		// Stable order (circle, then id): the learned set is a hash set.
		std::sort(rows.begin(), rows.end(), precedes_in_book);
		// No fallback rows: an empty book is the honest answer.
		return rows;
	}

	void in_game_screen::refresh_spell_book()
	{
		m_spell_book_dirty = false;
		// consumed here, whether or not a book is even open: a learn with no book open has nothing to advance
		const bool after_learn = m_spell_study_advance_pending;
		m_spell_study_advance_pending = false;
		if (dialog* book = m_dialogs.find(dialog_id::spell_book); book != nullptr)
		{
			// A studying book re-seats its study rows in place (magic-shop.md 5c.1).
			auto* spell_book = static_cast<spell_book_dialog*>(book);
			spell_book->set_spells(spell_book->studying() ? build_spell_study_rows() : build_spell_book_rows(),
			                       after_learn);
		}
	}

	//=============================================================================
	// The magic shop - the spell book STUDYING (.claude/design/plans/completed/magic-shop.md sect. 5c.1)
	//=============================================================================

	std::vector<spell_book_entry> in_game_screen::build_spell_study_rows() const
	{
		// Every listed plus every known spell, each judged against the player's INT, SPI and gold (display only).
		std::vector<spell_book_entry> rows = build_spell_book_rows();
		const int player_int = m_stats.attributes[stat_intelligence_index];
		const int player_spirit = m_stats.attributes[stat_spirit_index];
		// Every row carries a study verdict, known ones included (magic-shop.md sect. 5).
		for (spell_book_entry& mine : rows)
		{
			mine.int_unmet = player_int < mine.required_int;
			mine.spirit_unmet = player_spirit < mine.required_spirit;
		}
		for (const hb::shared::net::spell_shop_row& offered : m_spell_shop_rows)
		{
			if (m_learned_spells.contains(offered.spell_id))
			{
				continue; // known: already among the player's rows above, carrying the `known` state and its figures
			}
			const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(offered.spell_id);
			if (row == nullptr)
			{
				continue; // the cache has not delivered this spell - draw nothing rather than a guess, as above
			}
			spell_book_entry entry = make_spell_book_entry(*row);
			// an unknown spell cannot be cast, so it carries no CAST lock; its gates are the study figures below
			entry.lock = spell_text::spell_lock::none;
			entry.price = offered.price;
			// not for sale is the wire's own constant (and anything below it is malformed, so it reads the same)
			if (offered.price <= hb::shared::net::spell_shop_price_not_for_sale)
			{
				entry.study = spell_study_state::not_for_sale;
			}
			else
			{
				entry.int_unmet = player_int < entry.required_int;
				entry.spirit_unmet = player_spirit < entry.required_spirit;
				entry.gold_unmet = m_player_gold < offered.price;
				entry.study = (entry.int_unmet || entry.spirit_unmet || entry.gold_unmet) ? spell_study_state::short_of
				                                                                          : spell_study_state::learnable;
			}
			rows.push_back(std::move(entry));
		}
		// THE BOOK'S ORDER, circle then id - the order build_spell_book_rows already keeps - so a learned row
		// stays exactly where it stood as an unknown one, and learning never reshuffles the page being read.
		std::sort(rows.begin(), rows.end(), precedes_in_book);
		return rows;
	}

	std::string in_game_screen::spell_study_title() const
	{
		// The teacher's NAME is server-authored content: it resolves through the content cache and shows RAW on a
		// miss. Only the frame of the sentence is ours, in lang.json.
		namespace loc = hb::shared::game::localization;
		std::string teacher;
		if (const auto remote = m_remote_entities.find(m_spell_shop_npc_guid); remote != m_remote_entities.end())
		{
			if (const hb::shared::net::creature_cache_row* creature = m_context.content.creature_of(remote->second.creature_id);
			    creature != nullptr)
			{
				teacher = m_context.content.localization().resolve(loc::ns_creature, creature->internal_name,
				                                                   loc::field_name, creature->internal_name);
			}
		}
		if (teacher.empty())
		{
			return std::string(lang::get("spellbook.title")); // no teacher to name: the book's own title
		}
		return std::vformat(lang::get("spellbook.study_title"), std::make_format_args(teacher));
	}

	void in_game_screen::begin_spell_study(const hb::shared::net::spell_shop_open& open)
	{
		// One shop at a time: clear the guid first so the close does not read as a leave.
		if (m_shop_npc_guid != 0)
		{
			m_shop_npc_guid = 0;
			m_shop_stock.clear();
			m_shop_sold.clear();
			m_dialogs.close(dialog_id::shop_confirm);
			m_dialogs.close(dialog_id::shop);
		}
		const bool already_studying = m_spell_shop_npc_guid != 0;
		m_spell_shop_npc_guid = open.npc_guid;
		m_spell_shop_rows.assign(open.spells.begin(), open.spells.end());
		// the study REPLACES the conversation bar, as the item shop's window does (spell_shop_open sends no
		// npc_interact_end, so closing the bar is the client's job)
		if (m_npc_bar.active() && m_npc_bar.npc_guid() == open.npc_guid)
		{
			m_npc_bar.close();
		}
		// STUDYING DISARMS, AND NEVER ARMS: whatever was armed goes before the book turns into a shop
		disarm_spell();
		// Remember what the book WAS, so ending the study can put it back. A second spell_shop_open while already
		// studying keeps the first answer: the book the player had is the one from before the FIRST open.
		if (!already_studying)
		{
			m_study_opened_book = !m_dialogs.is_open(dialog_id::spell_book);
		}
		// Mint the book studying; open() replaces an open instance in place.
		m_dialogs.open(dialog_id::spell_book);
		hb::log::info("spell shop: studying with npc {} (shop {}, {} spell(s), book {})", open.npc_guid,
		              open.spell_shop_id, open.spells.size(), m_study_opened_book ? "opened" : "switched");
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "spell_study_opened", [&](journal_fields& fields)
		{
			fields.add("npc", open.npc_guid)
				.add("shop", open.spell_shop_id)
				.add("spells", open.spells.size())
				.add("opened_book", static_cast<int>(m_study_opened_book));
		});
#endif
	}

	void in_game_screen::end_spell_study(bool book_already_closed)
	{
		if (m_spell_shop_npc_guid == 0)
		{
			return;
		}
		const std::uint32_t teacher = m_spell_shop_npc_guid;
		// cleared FIRST: the book factory reads it, so the re-mint below comes back in NORMAL mode
		m_spell_shop_npc_guid = 0;
		m_spell_shop_rows.clear();
		// The pending learn id is kept: a refusal can arrive after npc_interact_end.
		m_dialogs.close(dialog_id::shop_confirm);
		// Leave the player with what they had: a book from before the study comes back in normal mode.
		if (m_study_opened_book)
		{
			if (!book_already_closed && m_dialogs.is_open(dialog_id::spell_book))
			{
				m_dialogs.close(dialog_id::spell_book);
			}
		}
		else
		{
			m_dialogs.open(dialog_id::spell_book);
		}
		m_study_opened_book = false;
		hb::log::info("spell shop: study with npc {} ended ({})", teacher,
		              book_already_closed ? "book closed" : "interaction ended");
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "spell_study_ended", [&](journal_fields& fields)
		{
			fields.add("npc", teacher).add("via", book_already_closed ? "book_closed" : "interaction_end");
		});
#endif
	}

	void in_game_screen::send_spell_shop_open_request(std::uint32_t npc_guid, std::uint32_t offering_id)
	{
		if (!m_networked)
		{
			return; // spell shops are server-run; a local test has no server to answer
		}
		hb::shared::net::spell_shop_open_request request;
		request.npc_guid = npc_guid;
		request.offering_id = offering_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_spell_learn_request(std::uint16_t spell_id)
	{
		if (!m_networked || m_spell_shop_npc_guid == 0 || spell_id == 0)
		{
			return; // the study ended under an open confirm (or a fixture row): nothing to ask anyone
		}
		hb::shared::net::spell_learn_request request;
		request.npc_guid = m_spell_shop_npc_guid;
		request.spell_id = spell_id;
		m_connection.queue(request.serialize());
		m_pending_learn_spell_id = spell_id;
		// No sound here: the confirm's Yes already played the interface click.
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "spell_learn_requested", [&](journal_fields& fields)
		{
			fields.add("spell", spell_id).add("npc", request.npc_guid);
		});
#endif
	}

	void in_game_screen::announce_spell_learn_result(std::uint16_t spell_id, game::spell_learn_result result)
	{
		// Every refusal names its reason (magic-shop.md sect. 4); `refused` stays generic.
		std::string_view line_id;
		switch (result)
		{
		case game::spell_learn_result::learned: line_id = "spellbook.learn.learned"; break;
		case game::spell_learn_result::not_enough_gold: line_id = "spellbook.learn.not_enough_gold"; break;
		case game::spell_learn_result::int_too_low: line_id = "spellbook.learn.int_too_low"; break;
		case game::spell_learn_result::spirit_too_low: line_id = "spellbook.learn.spirit_too_low"; break;
		case game::spell_learn_result::already_known: line_id = "spellbook.learn.already_known"; break;
		case game::spell_learn_result::not_for_sale: line_id = "spellbook.learn.not_for_sale"; break;
		case game::spell_learn_result::not_available: line_id = "spellbook.learn.not_available"; break;
		case game::spell_learn_result::level_too_low: line_id = "spellbook.learn.level_too_low"; break;
		case game::spell_learn_result::refused:
		default: line_id = "spellbook.learn.refused"; break;
		}
		// the spell's NAME resolves through the content cache (raw internal name on a miss, the raw id when the
		// cache has not delivered the spell at all) - server content is never pre-resolved into lang.json
		namespace loc = hb::shared::game::localization;
		std::string name = std::to_string(spell_id);
		if (const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(spell_id); row != nullptr)
		{
			name = m_context.content.localization().resolve(loc::ns_spell, row->spell_name, loc::field_name,
			                                                row->spell_name);
		}
		show_notice_text(std::vformat(lang::get(line_id), std::make_format_args(name)), ground_notice_seconds);
		if (result == game::spell_learn_result::learned)
		{
			// 1999's E23, the success sting - bound as an event in sounds.hba, never named here
			m_context.audio.play(sound_bindings::event("spell_learned"));
		}
	}

	std::unique_ptr<dialog> in_game_screen::make_spell_book_dialog()
	{
		// A study in progress mints the book studying (magic-shop.md 5c.1).
		const bool studying = m_spell_shop_npc_guid != 0;
		std::vector<spell_book_entry> rows = studying ? std::vector<spell_book_entry>{} : build_spell_book_rows();

		// The dev Magic page lists raw effect ids: an authoring harness, not a player surface.
		std::vector<std::string> preview_spell_ids;
		for (const spell_player::spell_entry& entry : m_spells.spells())
		{
			preview_spell_ids.push_back(entry.id);
		}
		// arming an effect and arming a spell are mutually exclusive (only one thing casts on the next click)
		spell_book_callbacks callbacks;
		callbacks.on_select_effect = [this](const std::string& effect_id)
		{
			m_cast_effect_id = effect_id;
			m_cast_spell_id.clear();
			m_cast_spell_row_id = 0;
			m_cast_arm = spell_arm_state::none; // an effect and a spell are mutually exclusive arms
		};
		callbacks.on_select_spell = [this](const spell_arm& armed) { arm_spell(armed); };
		callbacks.on_clear = [this]()
		{
			m_cast_effect_id.clear();
			disarm_spell();
		};
		callbacks.on_set_blend = [this](std::optional<effect_player::blend_mode> blend)
		{ m_cast_blend_override = blend; };
		// Yes on a learnable row's confirm. send_spell_learn_request re-checks that the study is still open, so a
		// confirm that outlived its book sends nothing.
		callbacks.on_learn_spell = [this](std::uint16_t spell_id) { send_spell_learn_request(spell_id); };
		// Study mode's auto-advance toggle, persisted like shop_skip_sell_confirm.
		callbacks.on_set_study_auto_advance = [this](bool on)
		{
			m_context.game.spell_study_auto_advance = on;
			if (m_context.persist_game_settings)
			{
				m_context.persist_game_settings();
			}
		};
		auto book = std::make_unique<spell_book_dialog>(std::move(rows), m_effects.ids(),
		                                                std::move(preview_spell_ids), std::move(callbacks));
		if (studying)
		{
			// before its first draw: no dev tabs. The toggle seeds from the player's persisted choice - default
			// on - so a fresh study session (a new NPC, or re-opening this one) always starts where they left it.
			book->begin_study(spell_study_title(), build_spell_study_rows(), m_context.game.spell_study_auto_advance);
		}
		return book;
	}

	//=============================================================================
	// Casting is two clicks (spells.md 4.32): ARM starts the server's wind-up, RELEASE carries the aim.
	// Nothing is predicted; the client decides only which spell and where.
	//=============================================================================

	void in_game_screen::arm_spell(const spell_arm& armed)
	{
		// A re-arm replaces the arm (spells.md 4.35d); the old arm's cancel echo is expected, not a world cancel.
		const bool replacing_server_arm = m_networked && m_cast_spell_row_id != 0 &&
		                                  (m_cast_arm != spell_arm_state::none || is_charging_spell());
		if (replacing_server_arm && armed.spell_id == 0)
		{
			// The new arm is local-only, so cancel the server's arm explicitly before it is overwritten.
			send_spell_cancel();
		}
		if (replacing_server_arm)
		{
			m_cast_cancel_echo_pending = true;
		}
		// Selecting a spell only arms it and asks for the wind-up; everything visible is the server's answer.
		m_cast_spell_id = armed.display_id;
		m_cast_spell_row_id = armed.spell_id;
		m_cast_effect_id.clear();
		m_cast_arm = spell_arm_state::armed;
		// Arm with the current facing; the arm request also cancels any previous arm (4.35d).
		send_spell_arm(m_cast_spell_row_id, static_cast<game::direction>(m_player.facing()));
	}

	void in_game_screen::cast_armed_spell(int screen_x, int screen_y)
	{
		if (m_cast_spell_id.empty())
		{
			return;
		}
		const game::tile_coord cursor_tile = tile_at_screen(screen_x, screen_y);
		// Aim is entity then tile for every spell: the silhouette's own tile, never the pixel's ground tile.
		// Legality is the server's (spells.md 4.56); our own body wins only where it is drawn on top.
		const cursor_pick hit = pick_at(screen_x, screen_y);
		const self_pick self = self_pick_at(screen_x, screen_y, hit);
		const remote_entity* picked = (!self.hides_pick && hit.identifiable) ? remote_of(hit.id) : nullptr;
		std::uint32_t target_id = 0;
		game::tile_coord tile = cursor_tile;
		if (picked != nullptr && picked->sim != nullptr)
		{
			target_id = hit.id;
			tile.x = picked->sim->tile_x();
			tile.y = picked->sim->tile_y();
		}
		else if (self.on_sprite)
		{
			target_id = m_player.id();
			tile.x = m_player.tile_x();
			tile.y = m_player.tile_y();
		}
		// Face the aim as the player turns; a self-cast keeps its facing (direction_to returns south for zero).
		const bool aiming_at_own_tile = tile.x == m_player.tile_x() && tile.y == m_player.tile_y();
		game::direction dir = static_cast<game::direction>(m_player.facing());
		if (!aiming_at_own_tile)
		{
			dir = game::direction_to(m_player.tile_x(), m_player.tile_y(), tile.x, tile.y);
		}
		// The aim goes to the server, which sends back everything shown; the caster turns to face it.
		m_player.set_direction(static_cast<std::uint8_t>(dir));
		send_spell_release(m_cast_spell_row_id, target_id, tile.x, tile.y, dir);
#ifdef DEF_CLAUDE_TESTING
		journal_cast_aim(target_id, tile, cursor_tile, picked == nullptr && self.on_sprite);
#endif

		if (m_cast_spell_row_id != 0)
		{
			// The aim is sent but the arm is not spent: a refused aim stays re-clickable, and further clicks are
			// swallowed until the server answers (it drops a second release as an anti-cheat signal).
			m_cast_arm = spell_arm_state::released;
			return;
		}
		// No server spell (dev Magic page): compose locally with its own movement lock.
		const double from_x = m_player.tile_x() * tile_pixels + tile_pixels / 2.0;
		const double from_y = m_player.tile_y() * tile_pixels + tile_pixels / 2.0;
		const double to_x = tile.x * tile_pixels + tile_pixels / 2.0;
		const double to_y = tile.y * tile_pixels + tile_pixels / 2.0;
		m_spells.cast(m_cast_spell_id, dir, from_x, from_y, to_x, to_y,
		              cast_launch_fraction * caster_body_height);
		m_cast_lock_seconds = m_spells.cast_length(m_cast_spell_id);
		if (m_cast_lock_seconds > 0.0)
		{
			m_has_move_goal = false;
			m_path.clear();
			m_path_index = 0;
		}
		// A local-only cast consumes its arm at the click; a server spell is disarmed by its resolve.
		disarm_spell();
	}

	void in_game_screen::disarm_spell()
	{
		m_cast_spell_id.clear();
		m_cast_spell_row_id = 0;
		m_cast_arm = spell_arm_state::none;
		// The local cast is over: the single reset point for the cancel-echo flag.
		m_cast_cancel_echo_pending = false;
		if (dialog* book = m_dialogs.find(dialog_id::spell_book); book != nullptr)
		{
			static_cast<spell_book_dialog*>(book)->clear_selection();
		}
	}

	bool in_game_screen::has_cancellable_cast() const
	{
		// Any cast the player can still call off (spells.md 4.35 point 4).
		return !m_cast_spell_id.empty() || is_charging_spell();
	}

	//=============================================================================
	// Movement input rules (HB-0354): a swing or a cast holds movement until it ends, then for
	// game::post_action_move_hold_seconds (the server refuses steps inside it too); a hit holds the player on the
	// tile until the reaction has played.
	// The hold gates movement only - attacks and casts never wait for it.
	//=============================================================================

	bool in_game_screen::swing_playing() const
	{
		// the busy window is shared with the flinch and the pickup; only an attack pose is a swing
		const auto act = static_cast<game::entity_action>(m_player.action());
		return m_swing_busy_seconds > 0.0
		       && (act == game::entity_action::attack_peace || act == game::entity_action::attack_combat);
	}

	in_game_screen::move_gate in_game_screen::movement_gate() const
	{
		if (cast_in_progress())
		{
			return move_gate::cast;
		}
		if (swing_playing())
		{
			return move_gate::swing;
		}
		if (m_server_stagger_seconds > 0.0 || m_player_flinch_seconds > 0.0)
		{
			return move_gate::hit_reaction;
		}
		if (m_move_hold_seconds > 0.0)
		{
			return move_gate::hold;
		}
		return move_gate::none;
	}

	void in_game_screen::note_local_stagger()
	{
		// the server's flinch_until: the hit animation's length from the hit itself, not from our visual impact
		m_server_stagger_seconds = std::max(
			m_server_stagger_seconds, m_player.action_duration(static_cast<std::uint8_t>(game::entity_action::hit)));
	}

	void in_game_screen::update_move_hold(double step_seconds)
	{
		m_server_stagger_seconds = std::max(0.0, m_server_stagger_seconds - step_seconds);
		m_move_hold_seconds = std::max(0.0, m_move_hold_seconds - step_seconds);
		const move_gate action = cast_in_progress() ? move_gate::cast
		                         : swing_playing()  ? move_gate::swing
		                                            : move_gate::none;
		// the falling edge catches every way a swing or a cast ends: resolved, refused, cancelled or interrupted
		if (m_last_action_gate != move_gate::none && action == move_gate::none)
		{
			m_move_hold_seconds = game::post_action_move_hold_seconds;
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::state_player, "move_hold_started", [&](journal_fields& fields)
			{
				const int hold_ms =
					static_cast<int>(game::post_action_move_hold_seconds * units::milliseconds_per_second);
				fields.add("after", move_gate_name(m_last_action_gate)).add("hold_ms", hold_ms);
			});
#endif
		}
		m_last_action_gate = action;
	}

#ifdef DEF_CLAUDE_TESTING
	std::string_view in_game_screen::move_gate_name(move_gate gate)
	{
		switch (gate)
		{
		case move_gate::cast: return "cast";
		case move_gate::swing: return "swing";
		case move_gate::hit_reaction: return "hit_reaction";
		case move_gate::hold: return "hold";
		case move_gate::none:
		default: return "none";
		}
	}

	double in_game_screen::move_gate_remaining_seconds(move_gate gate) const
	{
		switch (gate)
		{
		case move_gate::cast: return m_server_cast_seconds; // the wind-up; an aim in flight waits on the server
		case move_gate::swing: return m_swing_busy_seconds;
		case move_gate::hit_reaction: return std::max(m_server_stagger_seconds, m_player_flinch_seconds);
		case move_gate::hold: return m_move_hold_seconds;
		case move_gate::none:
		default: return 0.0;
		}
	}

	void in_game_screen::journal_move_gated(move_gate gate, std::string_view source) const
	{
		const int remaining_ms = static_cast<int>(move_gate_remaining_seconds(gate) * units::milliseconds_per_second);
		journal_record(journal_channel::state_player, "move_gated", [&](journal_fields& fields)
		{
			fields.add("reason", move_gate_name(gate)).add("remaining_ms", remaining_ms).add("source", source);
		});
	}
#endif

	void in_game_screen::cancel_armed_cast()
	{
		// The player gave the cast up (right-click or a step): tell the server (4.35c); local arms need nothing.
		const bool server_cast = m_networked && (m_cast_spell_row_id != 0 || is_charging_spell());
		if (server_cast)
		{
			send_spell_cancel(); // sent BEFORE the teardown, so its journal row still names the live cast
		}
		abandon_local_cast();
		if (server_cast)
		{
			// The echo is counted AFTER disarm_spell zeroed the counter, so the spell_cast_cancelled coming
			// back is recognised as our own doing rather than as the world taking a cast away.
			m_cast_cancel_echo_pending = true;
		}
	}

	void in_game_screen::apply_cast_notice(hb::shared::net::notice_code code)
	{
		// What a refusal does to the arm (spells.md 4.32); world cancels arrive as spell_cast_cancelled instead.
		switch (code)
		{
		case hb::shared::net::notice_code::out_of_range:
		case hb::shared::net::notice_code::no_valid_target:
		case hb::shared::net::notice_code::magic_forbidden:
		case hb::shared::net::notice_code::already_protected:
		case hb::shared::net::notice_code::safe_mode_forbids:
			// already_protected (4.46) and safe_mode_forbids belong here too: nothing was spent, so the arm is kept.
			return_release_to_armed();
			break;
		case hb::shared::net::notice_code::cast_interrupted:
		case hb::shared::net::notice_code::cast_failed:
			// Over without resolving (fizzle, death, warp): release the wind-up and drop the arm; idempotent.
			abandon_local_cast();
			break;
		case hb::shared::net::notice_code::not_enough_mana:
		case hb::shared::net::notice_code::spell_on_cooldown:
		case hb::shared::net::notice_code::int_too_low:
		case hb::shared::net::notice_code::level_too_low:
		case hb::shared::net::notice_code::spirit_too_low:
			// A refused arm: nothing to end, but the book's lit row must go. The three stat codes act identically.
			disarm_spell();
			break;
		case hb::shared::net::notice_code::status_forbids:
			apply_status_refusal();
			break;
		default:
			break; // every other notice is about something that is not a cast
		}
	}

	void in_game_screen::return_release_to_armed()
	{
		if (m_cast_arm == spell_arm_state::released)
		{
			m_cast_arm = spell_arm_state::armed;
		}
	}

	void in_game_screen::abandon_local_cast()
	{
		m_cast_lock_seconds = 0.0; // the LOCAL-only cast hold, if this was a dev-page cast
		// the wind-up's own output goes with the wind-up: pose, rune circle, charge voice, overhead name
		end_local_wind_up();
		m_say.clear_cast(m_player.id());
		disarm_spell(); // arm state + the book's row highlight, and it zeroes the echo counter
	}

	void in_game_screen::apply_status_refusal()
	{
		// With nothing armed it was an attack or a pickup, and the notice is all there is.
		if (m_cast_arm == spell_arm_state::armed)
		{
			disarm_spell();
		}
		else
		{
			return_release_to_armed();
		}
	}

	void in_game_screen::begin_server_wind_up(double charge_seconds, hb::shared::game::direction facing)
	{
		end_charge_output(); // a second begin replaces the first rather than stacking two circles
		m_server_cast_seconds = charge_seconds;
		// rooted for the wind-up, exactly as the server has us rooted: drop any walk in progress so the
		// caster stops where they stand rather than being rubber-banded back a step at a time
		m_has_move_goal = false;
		m_path.clear();
		m_path_index = 0;
		m_player.set_direction(static_cast<std::uint8_t>(facing));
		m_player.start_action(game::entity_action::spell_charge);

		// the feet effect, paced to fill the wind-up however the sheet was authored
		const double feet_x = m_player.tile_x() * tile_pixels + tile_pixels / 2.0;
		const double feet_y = m_player.tile_y() * tile_pixels + tile_pixels / 2.0;
		// At ground level, under the caster; the handle is kept so a refusal, death or warp can end it (IS-0011).
		m_charge_effect = m_effects.spawn_once(spell_charge_effect, feet_x, feet_y, m_context.target,
		                                       m_context.archives, charge_seconds, true);

		// The wind-up voice at the clip's natural speed (spells.md 4.82); only an abandoned cast cuts it.
		m_charge_voice = m_context.audio.play_stoppable(
			sound_bindings::character(sound_bindings::character_sound::cast, m_player.look().sex), feet_x,
			feet_y, m_player.id());
	}

	void in_game_screen::end_local_wind_up()
	{
		if (m_server_cast_seconds <= 0.0)
		{
			return;
		}
		m_server_cast_seconds = 0.0;
		// End the wind-up's own output with it (IS-0011); a remote cast's circle must not outlive its caster.
		end_charge_output();
		if (!m_player_dead)
		{
			m_player.start_rest(); // settle out of the charge pose
		}
	}

	void in_game_screen::end_charge_output()
	{
		m_effects.stop(m_charge_effect);
		m_context.audio.stop(m_charge_voice);
		m_charge_effect = invalid_effect_handle;
		m_charge_voice = invalid_voice_handle;
	}

	void in_game_screen::announce_cast_name(std::uint32_t caster_id, std::uint16_t spell_id)
	{
		// THE SPELL'S NAME, never the caster's (4.11): who cast it is answered by which character is playing
		// the animation, and the hover nameplate still answers "who is that" independently.
		const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(spell_id);
		if (row == nullptr || row->spell_name.empty())
		{
			return; // the cache has never delivered this spell: say nothing rather than invent a label
		}
		// server-authored content, resolved through the cache with the RAW internal name as the fallback, so
		// an un-localized spell reads `blizzard` over the caster on purpose (the house localization rule)
		namespace loc = hb::shared::game::localization;
		m_say.announce_cast(caster_id, m_context.content.localization().resolve(
		                                   loc::ns_spell, row->spell_name, loc::field_name, row->spell_name));
	}

	//=============================================================================
	// Spells on the wire (spells.md; protocol.h 0x00BB-0x00BF + 0x00C6 in, 0x00C3-0x00C5 out): the client
	// asks and renders exactly what comes back; the aim arrives on spell_cast_resolved, not on begin.
	//=============================================================================

	void in_game_screen::send_spell_arm(std::uint16_t spell_id, hb::shared::game::direction facing)
	{
		if (spell_id == 0 || !m_networked)
		{
			return; // an arm with no server spell behind it (the dev harness), or an offline screen
		}
		// Step 1: starts the wind-up and carries no aim; the server answers with spell_cast_begin.
		hb::shared::net::spell_arm_request arm;
		arm.spell_id = spell_id;
		arm.direction = static_cast<std::uint8_t>(facing);
		m_connection.queue(arm.serialize());
	}

	void in_game_screen::send_spell_release(std::uint16_t spell_id, std::uint32_t target_id, int tile_x,
	                                        int tile_y, hb::shared::game::direction facing)
	{
		if (spell_id == 0 || !m_networked)
		{
			return; // an arm with no server spell behind it (the dev harness), or an offline screen
		}
		// Step 2: may arrive during or after the wind-up; never gated on it.
		hb::shared::net::spell_release_request release;
		release.spell_id = spell_id;
		release.target_id = target_id;
		// the aim ALWAYS rides, even for an entity-aimed spell: the fields are fixed-size and the server
		// validates whichever one the spell's target_kind makes meaningful
		release.tile_x = static_cast<std::uint16_t>(std::max(0, tile_x));
		release.tile_y = static_cast<std::uint16_t>(std::max(0, tile_y));
		release.direction = static_cast<std::uint8_t>(facing);
		// Safe attack mode sampled at the release (spells.md 4.36/4.58): the latch alone, never a held Ctrl
		// (user rule, 2026-09-07). 1 = allies and caster protected, 0 = everything struck.
		release.safe_attack = spell_safe_attack_armed() ? 1 : 0;
		m_connection.queue(release.serialize());
	}

	void in_game_screen::send_spell_cancel()
	{
		if (!m_networked)
		{
			return; // an offline screen: there is no server holding a cast to release
		}
		// No payload: the server drops whatever this caster has armed; a cancel racing the resolve is a no-op.
		const hb::shared::net::spell_cancel_request cancel;
		m_connection.queue(cancel.serialize());
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "spell_cancel_sent", [&](journal_fields& fields)
		{
			fields.add("spell", m_cast_spell_id)
				.add("remaining_ms", static_cast<std::int64_t>(m_server_cast_seconds * units::milliseconds_per_second + 0.5));
		});
#endif
	}

	void in_game_screen::handle_spell_cast_begin(const hb::shared::net::spell_cast_begin& begin)
	{
		// The server's own cast_ms paces the circle; there is no client number to prefer.
		const double charge_seconds = std::max(0.0, begin.cast_ms / units::milliseconds_per_second);
		// begin.tile_x / tile_y are the caster's tile, not an aim. The overhead spell name (4.11) goes up at begin.
		announce_cast_name(begin.caster_id, begin.spell_id);
		if (begin.caster_id == m_player.id())
		{
			// Our own cast: the pose, circle, voice and root all start here, paced to the server's cast_ms.
			if (charge_seconds <= 0.0)
			{
				return; // an instant cast has no wind-up to show
			}
			begin_server_wind_up(charge_seconds, static_cast<hb::shared::game::direction>(begin.direction));
#ifdef DEF_CLAUDE_TESTING
			journal_spell_cast_begin(begin);
#endif
			return;
		}
		const auto found = m_remote_entities.find(begin.caster_id);
		if (found == m_remote_entities.end() || found->second.sim == nullptr)
		{
			return; // a caster outside our view: nothing to draw it on
		}
		remote_entity& caster = found->second;
		end_remote_charge(caster); // a second begin replaces the first rather than stacking two circles
		if (charge_seconds <= 0.0)
		{
			return; // an instant cast has no wind-up to show
		}
		caster.charge_seconds_left = charge_seconds;
		// face the caster at what they are aiming at, so the charge pose points the right way
		caster.sim->set_direction(begin.direction);
		caster.sim->start_action(static_cast<std::uint8_t>(game::entity_action::spell_charge));
		// The rune circle on someone else's feet, at ground level, paced to the server's window.
		const double feet_x = caster.sim->tile_x() * tile_pixels + tile_pixels / 2.0;
		const double feet_y = caster.sim->tile_y() * tile_pixels + tile_pixels / 2.0;
		caster.charge_effect = m_effects.spawn_once(spell_charge_effect, feet_x, feet_y, m_context.target,
		                                            m_context.archives, charge_seconds, true);
		// the caster's voice, positional like every other character sound (a distant cast is quiet)
		play_sound_at(*caster.sim, sound_bindings::character(sound_bindings::character_sound::cast,
		                                                     caster.sim->look().sex));
#ifdef DEF_CLAUDE_TESTING
		journal_spell_cast_begin(begin);
#endif
	}

	void in_game_screen::handle_spell_cast_cancelled(const hb::shared::net::spell_cast_cancelled& cancelled)
	{
		// A wind-up ended without firing on a caster we see: its circle, pose, voice and name come down.
		m_say.clear_cast(cancelled.caster_id);
#ifdef DEF_CLAUDE_TESTING
		const bool own_cast = cancelled.caster_id == m_player.id();
		journal_record(journal_channel::visual_effect, "spell_cast_cancelled", [&](journal_fields& fields)
		{
			fields.add("caster", cancelled.caster_id)
				.add("mine", own_cast)
				.add("echo", own_cast && m_cast_cancel_echo_pending);
		});
#endif
		if (cancelled.caster_id != m_player.id())
		{
			if (const auto found = m_remote_entities.find(cancelled.caster_id); found != m_remote_entities.end())
			{
				end_remote_charge(found->second);
			}
			return;
		}
		m_cast_lock_seconds = 0.0;
		end_local_wind_up();
		// Whose cancel was this? Only the re-arm's echo must not disarm; every other cancel does.
		// The flag fails safe: a lost one costs a re-pick, and it is reset on every route that ends a cast.
		if (m_cast_arm == spell_arm_state::none)
		{
			m_cast_cancel_echo_pending = false; // nothing local left to protect: a pending echo is stale
		}
		if (m_cast_cancel_echo_pending)
		{
			m_cast_cancel_echo_pending = false; // one echo per local abandon; the next cancel is news again
			return;
		}
		disarm_spell();
	}

	void in_game_screen::end_remote_charge(remote_entity& caster)
	{
		m_effects.stop(caster.charge_effect);
		caster.charge_effect = invalid_effect_handle;
		if (caster.charge_seconds_left > 0.0 && caster.sim != nullptr && !caster.dead)
		{
			caster.sim->start_rest(); // settle out of the charge pose
		}
		caster.charge_seconds_left = 0.0;
	}

	void in_game_screen::handle_spell_cast_resolved(const hb::shared::net::spell_cast_resolved& resolved)
	{
		// the wind-up is over the moment the cast lands, for a remote caster as much as for us
		if (resolved.caster_id == m_player.id())
		{
			// The cast fired, so its cry plays out (spells.md 4.82); let the handle go before ending the wind-up.
			m_charge_voice = invalid_voice_handle;
			end_local_wind_up();
			// The arm is spent here and only here; the book row un-lights (as Game.cpp:32499).
			disarm_spell();
		}
		else if (const auto found = m_remote_entities.find(resolved.caster_id); found != m_remote_entities.end())
		{
			end_remote_charge(found->second);
		}
		const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(resolved.spell_id);
		if (row == nullptr || row->display_id.empty())
		{
			// the cache does not hold this spell: draw NOTHING rather than guess at a look. The hits and the
			// statuses still apply - they carry their own meaning - so the cast is felt, not seen.
			hb::log::warning("spell resolve for unknown spell id {} (cache miss) - no visual", resolved.spell_id);
			return;
		}
		const double origin_x = resolved.origin_x * tile_pixels + tile_pixels / 2.0;
		const double origin_y = resolved.origin_y * tile_pixels + tile_pixels / 2.0;
		const auto direction = static_cast<hb::shared::game::direction>(resolved.direction);

		// REMEMBER THE SCHEDULE, so the spell_hit messages that follow can be placed on it. A hit says WHO
		// and HOW MUCH and never WHEN; the beat that named that target is the when.
		resolved_cast& memory = m_resolved_casts.emplace_back();
		memory.cast_id = resolved.cast_id;

		// Beat timing: the wire orders and spaces the beats, the authored volley sets the duration.
		std::vector<int> wire_offsets;
		wire_offsets.reserve(resolved.beats.size());
		for (const hb::shared::net::spell_beat& beat : resolved.beats)
		{
			wire_offsets.push_back(static_cast<int>(beat.offset_ms));
		}
		const std::vector<double> beat_delays = m_spells.beat_delays(row->display_id, wire_offsets);

		// One beat means the authored art is the whole picture; many beats mean the server owns the footprint.
		const bool authored_volley = resolved.beats.size() == 1;

		// The damaged footprint in whole tiles (2n+1 per axis); it sizes both the volley and the climax (spells.md
		// 4.33).
		const double block_width = row->area_x_tiles > 0 ? row->area_x_tiles * 2.0 + 1.0 : 0.0;
		const double block_height = row->area_y_tiles > 0 ? row->area_y_tiles * 2.0 + 1.0 : 0.0;

		bool sounded = false;
		std::size_t beat_index = 0;
		for (const hb::shared::net::spell_beat& beat : resolved.beats)
		{
			const double delay = beat_delays[beat_index++];
			const double to_x = beat.tile_x * tile_pixels + tile_pixels / 2.0;
			const double to_y = beat.tile_y * tile_pixels + tile_pixels / 2.0;
			// A beat is a tile, not a hit: its target_id is only an anchor for numbers that arrive separately.
			if (authored_volley)
			{
				m_spells.cast_volley_beat(row->display_id, direction, origin_x, origin_y, to_x, to_y,
				                          cast_launch_fraction * caster_body_height, delay, beat.variant,
				                          !sounded, block_width, block_height, resolved.cast_id);
			}
			else
			{
				m_spells.cast_beat(row->display_id, direction, origin_x, origin_y, to_x, to_y,
				                   cast_launch_fraction * caster_body_height, delay, beat.variant, !sounded,
				                   resolved.cast_id);
			}
			sounded = true;
			if (beat.target_id != 0)
			{
				// the FIRST beat naming a target wins: a corridor may cross the same character twice, and the
				// flinch belongs with the first thing that reached them
				const auto already = std::find_if(memory.anchors.begin(), memory.anchors.end(),
				                                  [&](const std::pair<std::uint32_t, double>& anchor)
				                                  { return anchor.first == beat.target_id; });
				if (already == memory.anchors.end())
				{
					memory.anchors.push_back({beat.target_id, delay});
				}
			}
		}
		// The climax, once, on the aimed tile, after the last beat.
		if (m_spells.has_end_burst(row->display_id) && !beat_delays.empty())
		{
			const double last_beat = *std::max_element(beat_delays.begin(), beat_delays.end());
			const double aim_x = resolved.aim_x * tile_pixels + tile_pixels / 2.0;
			const double aim_y = resolved.aim_y * tile_pixels + tile_pixels / 2.0;
			// THE BLOCK IS THE ROW'S, not the spell file's - measured once above the beat loop, because the
			// volley is now sized by the same box and the two must not be able to disagree.
			m_spells.cast_end_burst(row->display_id, direction, origin_x, origin_y, aim_x, aim_y,
			                        cast_launch_fraction * caster_body_height, last_beat, block_width,
			                        block_height);
		}
		// Place any hits that arrived before their schedule; the server's ordering is not ours to depend on.
		for (pending_impact& impact : m_pending_impacts)
		{
			if (impact.cast_id != resolved.cast_id)
			{
				continue;
			}
			for (const std::pair<std::uint32_t, double>& anchor : memory.anchors)
			{
				if (anchor.first == impact.target_id)
				{
					impact.remaining_seconds = anchor.second;
					break;
				}
			}
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "spell_cast_resolved", [&](journal_fields& fields)
		{
			fields.add("cast", resolved.cast_id)
				.add("caster", resolved.caster_id)
				.add("spell", resolved.spell_id)
				.add("display", row->display_id)
				.add("beats", resolved.beats.size());
		});
#endif
	}

	void in_game_screen::mark_spell_word(pending_impact& impact, std::string_view line_id, bool local_is_involved)
	{
		impact.label = std::string(lang::get(line_id));
		impact.show_number = local_is_involved;
		impact.flinch = false;
	}

	void in_game_screen::mark_evaded(pending_impact& impact, evade_source source)
	{
		// The word is feedback about the TARGET, so it is not gated on the local player being involved.
		constexpr bool shown_to_every_observer = true;
		mark_spell_word(impact, evade_word_line, shown_to_every_observer);
		impact.evade = source;
	}

	void in_game_screen::spawn_evade_word(const pending_impact& impact, double foot_world_x,
	                                      double readout_world_y)
	{
		const bool already_showing = std::any_of(m_damage_numbers.begin(), m_damage_numbers.end(),
		                                         [&](const damage_number& number)
		                                         { return number.evade && number.anchor_id == impact.target_id; });
		if (!already_showing)
		{
			spawn_spell_number(impact.target_id, impact.amount, foot_world_x, readout_world_y, impact.from_spell,
			                   impact.element, impact.label, impact.is_heal, impact.splash);
			m_damage_numbers.back().evade = true;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_damage, "evade_word", [&](journal_fields& fields)
		{
			fields.add("target", impact.target_id)
				.add("source", impact.evade == evade_source::melee ? "melee" : "spell")
				.add("shown", !already_showing);
		});
#endif
	}

	void in_game_screen::mark_spell_landed(pending_impact& impact, const hb::shared::net::spell_hit& hit,
	                                       bool local_is_involved) const
	{
		// amount is damage, or HEALING as a NEGATIVE. A landed payload of 0 is legitimate (a status-only
		// outcome) and reads out as nothing rather than as "-0pts".
		impact.amount = std::abs(hit.amount);
		impact.is_heal = hit.amount < 0;
		// A heal on the local player reads out from the entity_hp push only (user, 2026-09-06: no double "+N");
		// exact because the applied delta and the pool gain are always the same figure.
		impact.show_number =
			local_is_involved && hit.amount != 0 && !(impact.is_heal && hit.target_id == m_player.id());
		// Only damage staggers (user, 2026-09-06): heals and status-only payloads do not flinch.
		impact.flinch = hit.amount > 0;
		// A survived hit sounds its recoil (1999 sent magic damage as the blow's damage motion).
		impact.hit_sounds = impact.from_spell && hit.amount > 0 && hit.killed == 0;
	}

	void in_game_screen::handle_spell_hit(const hb::shared::net::spell_hit& hit)
	{
		const auto result = static_cast<hb::shared::game::spell_hit_result>(hit.result);
		const auto element = static_cast<hb::shared::game::damage_element>(hit.element);
		// Read out on the beat that anchored this target; the ordinary path now that hits follow the resolve.
		double delay = 0.0;
		for (const resolved_cast& cast : m_resolved_casts)
		{
			if (cast.cast_id != hit.cast_id)
			{
				continue;
			}
			for (const std::pair<std::uint32_t, double>& anchor : cast.anchors)
			{
				if (anchor.first == hit.target_id)
				{
					delay = std::max(0.0, anchor.second - cast.age_seconds);
					break;
				}
			}
			break;
		}
		// Only a blow the local player dealt or took reads out; the flinch is not gated.
		const bool local_is_involved = hit.caster_id == m_player.id() || hit.target_id == m_player.id();
		// HB-0354: surviving damage staggers us on the server from now (a heal is a negative amount)
		if (hit.target_id == m_player.id() && hit.amount > 0 && hit.killed == 0)
		{
			note_local_stagger();
		}
		pending_impact impact;
		impact.target_id = hit.target_id;
		impact.remaining_seconds = delay;
		// A spell is decided by spell_id alone: a status tick has spell_id 0 and element 0 (Magic, 4.73b).
		impact.from_spell = hit.spell_id != 0;
		impact.element = element;
		impact.cast_id = hit.cast_id;
		// Direct or splash, straight off the wire; a separate axis from `result`.
		impact.splash = hit.splash != 0;
		switch (result)
		{
		case hb::shared::game::spell_hit_result::resisted:
			// A resist reads out as a word, so it is not mistaken for a cast that never fired.
			mark_spell_word(impact, "spell.hit.resisted", local_is_involved);
			break;
		case hb::shared::game::spell_hit_result::immune:
			mark_spell_word(impact, "spell.hit.immune", local_is_involved);
			break;
		case hb::shared::game::spell_hit_result::evaded:
			mark_evaded(impact, evade_source::spell);
			break;
		case hb::shared::game::spell_hit_result::landed:
		default:
			mark_spell_landed(impact, hit, local_is_involved);
			break;
		}
		m_pending_impacts.push_back(impact);

		// death: exactly as a killing swing is handled, so a spell kill and a melee kill retire a body the
		// same way (the corpse fades on the server's entity_vanished rather than popping)
		if (hit.killed != 0)
		{
			if (hit.target_id == m_player.id())
			{
				mark_local_player_dead();
				play_sound_at(m_player, sound_bindings::character(sound_bindings::character_sound::dying,
				                                                  m_player.look().sex));
			}
			else if (const auto found = m_remote_entities.find(hit.target_id); found != m_remote_entities.end())
			{
				remote_entity& target = found->second;
				end_remote_charge(target); // a caster killed mid-wind-up takes its circle with it
				target.dead = true;
				if (target.sim != nullptr)
				{
					target.sim->start_action(target.is_creature
					                             ? static_cast<std::uint8_t>(game::creature_action::dying)
					                             : static_cast<std::uint8_t>(game::entity_action::dying));
					if (target.is_creature)
					{
						play_creature_sound(target, sound_bindings::creature_sound::dying);
					}
					else
					{
						play_sound_at(*target.sim,
						              sound_bindings::character(sound_bindings::character_sound::dying,
						                                        target.sim->look().sex));
					}
				}
			}
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_damage, "spell_hit", [&](journal_fields& fields)
		{
			fields.add("cast", hit.cast_id)
				.add("caster", hit.caster_id)
				.add("target", hit.target_id)
				.add("spell", hit.spell_id)
				.add("element", static_cast<int>(hit.element))
				.add("result", static_cast<int>(hit.result))
				.add("killed", hit.killed != 0)
				.add("splash", hit.splash != 0)
				.add("amount", hit.amount)
				.add("delay", delay);
		});
#endif
	}

	void in_game_screen::handle_ground_field_appeared(const hb::shared::net::ground_field_appeared& appeared)
	{
		const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(appeared.spell_id);
		if (row == nullptr || row->display_id.empty())
		{
			// Cache miss: say so once and draw nothing; the hazard's hits still read out.
			hb::log::warning("ground field cell {} names unknown spell id {} (cache miss) - no visual",
			                 appeared.field_cell_id, appeared.spell_id);
			return;
		}
		// THE TILE CENTRE, exactly as a beat's is. A cell is one tile and nothing about it is sub-tile.
		const double world_x = appeared.x * tile_pixels + tile_pixels / 2.0;
		const double world_y = appeared.y * tile_pixels + tile_pixels / 2.0;
		m_spells.place_field_cell(appeared.field_cell_id, appeared.field_id, row->display_id, world_x, world_y,
		                          appeared.age_ms, appeared.remaining_ms);
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "ground_field_appeared", [&](journal_fields& fields)
		{
			fields.add("cell", appeared.field_cell_id)
				.add("field", appeared.field_id)
				.add("spell", appeared.spell_id)
				.add("display", row->display_id)
				.add("tile_x", static_cast<int>(appeared.x))
				.add("tile_y", static_cast<int>(appeared.y))
				.add("age_ms", appeared.age_ms)
				.add("remaining_ms", appeared.remaining_ms)
				.add("caster", appeared.caster_id);
		});
#endif
	}

	void in_game_screen::handle_ground_field_vanished(const hb::shared::net::ground_field_vanished& vanished)
	{
		const auto reason = static_cast<hb::shared::game::field_vanish_reason>(vanished.reason);
		// Expiry and removal play the outro; leaving the interest area does not (unknown codes play it).
		const bool play_outro = reason != hb::shared::game::field_vanish_reason::left_area;
		m_spells.retire_field_cell(vanished.field_cell_id, play_outro);
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "ground_field_vanished", [&](journal_fields& fields)
		{
			fields.add("cell", vanished.field_cell_id)
				.add("reason", static_cast<int>(vanished.reason))
				.add("outro", play_outro);
		});
#endif
	}

	void in_game_screen::handle_status_effects(const hb::shared::net::entity_status_effects& statuses)
	{
		// The message is the complete list: assign, never merge; remaining_ms is only a display hint.
		// The revision bump tells the fade a fresh remaining_ms landed.
		if (statuses.object_id == m_player.id())
		{
			m_player_statuses = statuses.statuses;
			++m_player_statuses_revision;
			// STAMPED HERE, at delivery, because the icon row and the overlay fade both turn remaining_ms into
			// an absolute deadline and the frame that consumes it is later than the frame that received it.
			m_player_statuses_received_at = std::chrono::steady_clock::now();
		}
		else if (const auto found = m_remote_entities.find(statuses.object_id); found != m_remote_entities.end())
		{
			found->second.statuses = statuses.statuses;
			++found->second.statuses_revision;
			found->second.statuses_received_at = std::chrono::steady_clock::now();
		}
#ifdef DEF_CLAUDE_TESTING
		// Journal what the id resolves to as well; an empty pair means the cache is not delivered.
		journal_record(journal_channel::state_entity, "status_effects", [&](journal_fields& fields)
		{
			fields.add("object", statuses.object_id).add("count", statuses.statuses.size());
			if (!statuses.statuses.empty())
			{
				const hb::shared::net::active_status_entry& first = statuses.statuses.front();
				fields.add("first_status", first.status_effect_id)
					.add("first_remaining_ms", first.remaining_ms)
					.add("first_stacks", first.stacks);
				const hb::shared::net::status_effect_cache_row* row =
					m_context.content.status_effect_of(first.status_effect_id);
				fields.add("first_name", row != nullptr ? row->internal_name : std::string{})
					.add("first_aura", row != nullptr ? row->display_id : std::string{});
			}
		});
#endif
	}

	std::unique_ptr<dialog> in_game_screen::make_shop_dialog()
	{
		auto shop = std::make_unique<shop_dialog>(dialog_id::shop);
		shop->set_wearer_sex(m_player.look().sex);
		shop->set_skip_sell_confirm(m_context.game.shop_skip_sell_confirm);
		shop->set_rates(m_shop_rates);
		// every action routes to a wire sender; the SERVER moves the money/items and answers with
		// inventory_update (+ shop_state for the buy-back pool), so nothing here mutates the bag optimistically
		shop->set_buy_handler([this](int stock_index, int quantity)
		                      {
			                      if (stock_index >= 0 && stock_index < static_cast<int>(m_shop_stock.size()))
			                      {
				                      send_shop_buy_request(m_shop_stock[static_cast<std::size_t>(stock_index)].item_id,
				                                            quantity);
			                      }
		                      });
		// selling a STACK opens the amount picker first (how many?); a single item sells at once. The shop's
		// own sell-confirm (when not skipped) has already run by the time this terminal handler fires.
		shop->set_sell_handler([this](std::uint64_t guid)
		                       {
			                       if (item_bag_quantity(guid) > 1)
			                       {
				                       open_sell_quantity(guid);
				                       return;
			                       }
			                       send_shop_sell_request(guid, 1);
		                       });
		shop->set_buyback_handler([this](int sold_index)
		                          {
			                          if (sold_index >= 0 && sold_index < static_cast<int>(m_shop_sold.size()))
			                          {
				                          send_shop_buyback_request(
					                          m_shop_sold[static_cast<std::size_t>(sold_index)].buyback_id);
			                          }
		                          });
		shop->set_repair_handler([this](std::uint64_t guid) { send_shop_repair_request(guid, false); });
		shop->set_repair_all_handler([this]() { send_shop_repair_request(0, true); });
		// the sell confirm shows the real dropped item + what the shop pays for the whole stack (the server
		// credits sell_price x quantity, so the display multiplies the same way)
		shop->set_sell_item_resolver(
			[this](std::uint64_t guid, panel_item& out, int& sale)
			{
				const panel_item* owned = find_owned_item_by_guid(guid);
				if (owned == nullptr)
				{
					return false;
				}
				out = *owned;
				sale = owned->sell_price * std::max(1, owned->quantity);
				return true;
			});
		// the repair slot reads the live instance wear; sell_price rides on the panel_item so the dialog's
		// shared-formula cost read-out is exactly what the server debits
		shop->set_repair_resolver(
			[this](std::uint64_t guid, panel_item& out, int& cur, int& max)
			{
				const panel_item* owned = find_owned_item_by_guid(guid);
				if (owned == nullptr)
				{
					return false;
				}
				out = *owned;
				cur = owned->current_durability;
				max = owned->max_durability;
				return true;
			});
		// the sell confirm's "skip this dialog" tick persists like the drop warning (client.json)
		shop->set_skip_change_handler([this](bool skip)
		                              {
			                              m_context.game.shop_skip_sell_confirm = skip;
			                              if (m_context.persist_game_settings)
			                              {
				                              m_context.persist_game_settings();
			                              }
		                              });
		return shop;
	}

	hb::shared::game::offering_kind in_game_screen::offering_kind_of(std::uint32_t npc_guid,
	                                                                 std::uint32_t offering_id) const
	{
		const auto remote = m_remote_entities.find(npc_guid);
		if (remote != m_remote_entities.end())
		{
			for (const hb::shared::net::npc_offering_row& offering :
			     m_context.content.offerings_of(remote->second.creature_id))
			{
				if (offering.id == offering_id)
				{
					return static_cast<game::offering_kind>(offering.kind);
				}
			}
		}
		return game::offering_kind::talk; // unresolvable: fall through to the talk path (server re-validates)
	}

	panel_item in_game_screen::make_shop_panel_item(std::uint32_t item_id, int quantity) const
	{
		panel_item entry;
		entry.item_id = static_cast<int>(item_id);
		entry.quantity = std::max(1, quantity);
		const hb::shared::net::item_cache_row* def = m_context.content.item_of(static_cast<std::uint16_t>(item_id));
		if (def == nullptr)
		{
			// a cache miss (an item authored after the last sync): a placeholder icon rather than a crash -
			// the same recovery the inventory stream uses
			hb::log::warning("shop: item_id {} not in the items cache (placeholder ware)", item_id);
			return entry;
		}
		apply_item_definition(entry, *def);
		// a shop ware displays whole: full durability of the definition's max (0/0 = indestructible)
		entry.max_durability = static_cast<int>(def->max_durability);
		entry.current_durability = static_cast<int>(def->max_durability);
		return entry;
	}

	void in_game_screen::refresh_shop_lists()
	{
		auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop);
		if (shop == nullptr)
		{
			return;
		}
		std::vector<shop_stock_entry> stock;
		stock.reserve(m_shop_stock.size());
		for (const hb::shared::net::shop_stock_row& row : m_shop_stock)
		{
			shop_stock_entry entry;
			entry.item = make_shop_panel_item(row.item_id, 1);
			entry.buy_price = row.buy_price;
			stock.push_back(std::move(entry));
		}
		shop->set_stock(stock);
		std::vector<shop_sold_entry> sold;
		sold.reserve(m_shop_sold.size());
		for (const hb::shared::net::shop_sold_row& row : m_shop_sold)
		{
			shop_sold_entry entry;
			entry.item = make_shop_panel_item(row.item_id, static_cast<int>(row.quantity));
			entry.sale_value = row.sale_value;
			sold.push_back(std::move(entry));
		}
		shop->set_sold(sold);
	}

	void in_game_screen::refresh_shop_wallet()
	{
		std::int64_t gold = 0;
		std::int64_t repair_total = 0;
		const auto tally = [&](const panel_item& item)
		{
			if (item.item_id == game::gold_item_id)
			{
				gold += item.quantity;
			}
			repair_total +=
				game::shop_repair_cost(item.current_durability, item.max_durability, item.sell_price, m_shop_rates);
		};
		for (const panel_item& owned : m_owned_items)
		{
			tally(owned);
		}
		for (const panel_item& worn : m_equipped_items)
		{
			tally(worn);
		}
		constexpr std::int64_t display_cap = std::numeric_limits<int>::max();
		m_player_gold = static_cast<int>(std::min(gold, display_cap));
		m_repair_all_cost = static_cast<int>(std::min(repair_total, display_cap));
	}

	const panel_item* in_game_screen::find_owned_item_by_guid(std::uint64_t guid) const
	{
		for (const panel_item& owned : m_owned_items)
		{
			if (owned.guid == guid)
			{
				return &owned;
			}
		}
		for (const panel_item& worn : m_equipped_items)
		{
			if (worn.guid == guid)
			{
				return &worn;
			}
		}
		return nullptr;
	}

	std::unique_ptr<dialog> in_game_screen::make_minimap_dialog()
	{
		auto mm = std::make_unique<minimap_dialog>();
		mm->set_minimap(&m_minimap);
		// a wheel-zoom over the minimap mirrors into the Settings Debug tab's minimap-zoom control (one source).
		mm->set_zoom_changed_handler(
			[this]() { m_context.game.debug_minimap_zoom = static_cast<int>(m_minimap.zoom()); });
		return mm;
	}

	std::unique_ptr<dialog> in_game_screen::make_big_map_dialog()
	{
		auto bm = std::make_unique<bigmap_dialog>();
		bm->set_minimap(&m_minimap); // the near-full-screen map draws the same per-map LOD pyramid, zoomed + panned
		return bm;
	}

	void in_game_screen::feed_map_windows_player(double extra_seconds)
	{
		// entity_render_center is the tile CENTRE the camera follows, in world px; the maps take the tile index
		constexpr double tile_centre = 0.5;
		const world_point centre = entity_render_center(m_player, extra_seconds, tile_pixels);
		const double tile_x = centre.x / tile_pixels - tile_centre;
		const double tile_y = centre.y / tile_pixels - tile_centre;
		if (auto* mm = m_dialogs.find_as<minimap_dialog>(dialog_id::minimap))
		{
			mm->set_player(tile_x, tile_y);
			mm->set_coordinates(m_player.tile_x(), m_player.tile_y()); // the tab shows the tile, not the glide
		}
		if (auto* bm = m_dialogs.find_as<bigmap_dialog>(dialog_id::big_map))
		{
			bm->set_player(tile_x, tile_y);
		}
	}

	bool in_game_screen::drop_item_on_player_tile(const drag_payload& payload)
	{
		if (m_player_dead)
		{
			return false; // no dropping while dead (the source snaps the icon back)
		}
		// Drop on the player's tile only when released over the world, not over a window.
		if (m_dialogs.point_over_any_open_window(m_context))
		{
			return false;
		}
		if (!m_networked)
		{
			return false; // no server to drop onto (the source snaps the icon back)
		}
		// With the drop warning on, the confirm comes first and chains into the amount picker for a stack.
		if (m_context.game.warn_before_dropping)
		{
			m_pending_drop_guid = payload.guid;
			m_dialogs.open(dialog_id::drop_confirm);
			if (auto* confirm = m_dialogs.find_as<drop_confirm_dialog>(dialog_id::drop_confirm))
			{
				confirm->set_message(drop_confirm_message(payload.guid));
			}
			return true; // handled: the source clears its drag; the modal decides the item's fate
		}
		if (item_bag_quantity(payload.guid) > 1)
		{
			m_pending_drop_guid = payload.guid;
			open_drop_quantity(payload.guid);
			return true;
		}
		perform_drop(payload.guid, 1);
		return true; // handled: the drag does not snap back
	}

	void in_game_screen::open_drop_quantity(std::uint64_t guid)
	{
		m_dialogs.open(dialog_id::quantity);
		if (auto* picker = m_dialogs.find_as<quantity_dialog>(dialog_id::quantity))
		{
			picker->set_on_result([this](bool confirmed, int quantity) { on_drop_quantity(confirmed, quantity); });
			picker->configure(std::string(lang::get("world.quantity_drop_prompt")), item_bag_quantity(guid),
			                  std::string(lang::get("world.drop_confirm_yes")));
		}
	}

	int in_game_screen::item_bag_quantity(std::uint64_t guid) const
	{
		// one owned-then-equipped scan (equipped items never stack, but the lookup still covers them)
		const panel_item* item = find_owned_item_by_guid(guid);
		return item != nullptr ? item->quantity : 0;
	}

	void in_game_screen::perform_drop(std::uint64_t guid, int quantity)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::drop_item_request request;
		request.guid = guid;
		request.quantity = static_cast<std::uint32_t>(std::max(0, quantity));
		m_connection.queue(request.serialize());
		// the thud of it landing, at the player's feet (it drops on our own tile). Positional, so another
		// player dropping something nearby is audible - unlike equip, which stays private.
		play_sound_at(m_player, sound_bindings::event("item_drop"));
		// Reflect the drop optimistically; the server's inventory_update corrects a rejection.
		const auto apply = [&](std::vector<panel_item>& items)
		{
			for (auto it = items.begin(); it != items.end(); ++it)
			{
				if (it->guid != guid)
				{
					continue;
				}
				if (quantity <= 0 || quantity >= it->quantity)
				{
					items.erase(it);
				}
				else
				{
					it->quantity -= quantity;
				}
				return;
			}
		};
		apply(m_owned_items);
		apply(m_equipped_items);
	}

	void in_game_screen::on_drop_quantity(bool confirmed, int quantity)
	{
		if (confirmed && m_pending_drop_guid != 0 && quantity > 0)
		{
			perform_drop(m_pending_drop_guid, quantity);
		}
		m_pending_drop_guid = 0;
	}

	void in_game_screen::open_sell_quantity(std::uint64_t guid)
	{
		m_pending_sell_guid = guid;
		m_dialogs.open(dialog_id::quantity);
		if (auto* picker = m_dialogs.find_as<quantity_dialog>(dialog_id::quantity))
		{
			picker->set_on_result([this](bool confirmed, int quantity) { on_sell_quantity(confirmed, quantity); });
			picker->configure(std::string(lang::get("shop.sell_quantity_prompt")), item_bag_quantity(guid),
			                  std::string(lang::get("shop.sell_quantity_confirm")));
		}
	}

	void in_game_screen::on_sell_quantity(bool confirmed, int quantity)
	{
		if (confirmed && m_pending_sell_guid != 0 && quantity > 0)
		{
			send_shop_sell_request(m_pending_sell_guid, quantity);
		}
		m_pending_sell_guid = 0;
	}

	void in_game_screen::on_drop_confirm(bool confirmed, bool dont_ask_again)
	{
		if (dont_ask_again)
		{
			m_context.game.warn_before_dropping = false; // future drops skip the confirm
			if (m_context.persist_game_settings)
			{
				m_context.persist_game_settings();
			}
		}
		if (!confirmed || m_pending_drop_guid == 0)
		{
			m_pending_drop_guid = 0;
			return;
		}
		// a confirmed STACK now goes to the amount picker (which keeps m_pending_drop_guid for on_drop_quantity);
		// a single confirmed item drops at once.
		if (item_bag_quantity(m_pending_drop_guid) > 1)
		{
			open_drop_quantity(m_pending_drop_guid);
			return; // leave m_pending_drop_guid set - the amount picker resolves it
		}
		perform_drop(m_pending_drop_guid, 1);
		m_pending_drop_guid = 0;
	}

	std::string in_game_screen::drop_confirm_message(std::uint64_t guid) const
	{
		namespace loc = hb::shared::game::localization;
		// name the item in the prompt when we can, localized through the content cache (key 'item.<name>.name') so
		// it matches the tooltip; the raw internal name is the key + the fallback. Else a generic prompt.
		const panel_item* item = find_owned_item_by_guid(guid);
		if (item != nullptr && !item->name.empty())
		{
			std::string display =
				m_context.content.localization().resolve(loc::ns_item, item->name, loc::field_name, item->name);
			return std::vformat(lang::get("world.drop_confirm"), std::make_format_args(display));
		}
		return std::string(lang::get("world.drop_confirm_generic"));
	}

	bool in_game_screen::zone_blocks_damage(const game::entity& target) const
	{
		// In a no-combat zone a swing does nothing, so the cursor does not advertise one.
		return !m_map_damage_allowed || m_map.is_nodamage(m_player.tile_x(), m_player.tile_y()) ||
		       m_map.is_nodamage(target.tile_x(), target.tile_y());
	}

	bool in_game_screen::attackable_target(const remote_entity& remote) const
	{
		if (remote.sim == nullptr || remote.dead)
		{
			return false; // a corpse is identifiable (read who died) but never a target; the server refuses too
		}
		const game::entity& target = *remote.sim;
		if (zone_blocks_damage(target))
		{
			return false;
		}
		// Pass the entity's kind, so PvP rules apply. identity_of, not viewed_identity_of: Illusion's lie
		// stops at the nameplate and must not take away the victim's ability to swing back.
		const game::combatant_identity target_identity = identity_of(target, !remote.is_creature);
		// The shared permission rule, the same one the server's damage gate calls.
		const game::attack_permission permission =
			game::attack_permission_of(identity_of(m_player, true), target_identity);
		if (permission == game::attack_permission::forbidden)
		{
			return false; // turning safe attack mode off does not open this one (a keeper, or a PvP immunity)
		}
		// Client-only input gate from the original (Game.cpp:31884): a player target needs safe attack mode off.
		// It only narrows what the server permits. needs_force now means "protectable" (4.58).
		if (permission == game::attack_permission::needs_force || !remote.is_creature)
		{
			return !melee_safe_attack_armed();
		}
		return true;
	}

	bool in_game_screen::melee_safe_attack_armed() const
	{
		// Safe attack mode for a swing (spells.md 4.58): the latch, with a held Ctrl as a momentary override.
		// The one reading of it for physical combat: cursor, click gate, hold-repeat and attack_request.
		return m_context.game.safe_attack && !m_context.ctrl_down;
	}

	bool in_game_screen::spell_safe_attack_armed() const
	{
		// Safe attack mode for a cast: the latch alone; Ctrl is physical allied combat only (user rule, 2026-09-07).
		return m_context.game.safe_attack;
	}

	int in_game_screen::cursor_frame() const
	{
		// input locked during a teleport transition -> the hourglass
		if (m_warp_fade != warp_fade::none)
		{
			return cursor_frame_hourglass;
		}
		// An armed spell awaiting its aim keeps the cast cursor, tested before the wait cursor.
		if (!m_cast_spell_id.empty() && m_cast_arm != spell_arm_state::released)
		{
			return cursor_frame_cast;
		}
		// winding up a cast with nothing left to aim: the SERVER has the caster rooted and every world command
		// is swallowed, so show the same wait cursor a warp does.
		if (is_charging_spell())
		{
			return cursor_frame_hourglass;
		}
		if (m_phase != phase::entered)
		{
			return cursor_frame_default;
		}
		// dead: every world command is swallowed until revive, so never advertise an attack/pickup affordance -
		// the plain pointer (the Revive window + HUD are still clickable)
		if (m_player_dead)
		{
			return cursor_frame_default;
		}
		// an armed spell-book effect OR spell: show the casting cursor everywhere, so a click casts (not a move)
		if (!m_cast_effect_id.empty() || !m_cast_spell_id.empty())
		{
			return cursor_frame_cast;
		}
		// Over a streamed entity the cursor reads the frame's pick, unless our own body is drawn at that pixel.
		if (m_cursor_pick.identifiable && !m_cursor_self.hides_pick)
		{
			if (const remote_entity* hovered = remote_of(m_cursor_pick.id); hovered != nullptr)
			{
				// Sword exactly when a swing would land; actionable for a keeper or talkable NPC; else the pointer.
				if (m_cursor_pick.attackable)
				{
					return cursor_frame_sword;
				}
				if (m_cursor_pick.interactable)
				{
					return cursor_frame_actionable; // a talkable NPC: a click opens the conversation
				}
				if (hovered->sim != nullptr && hovered->sim->is_invulnerable())
				{
					return cursor_frame_actionable; // a keeper: interact, never attack
				}
				return cursor_frame_default; // passive (a corpse included): plain pointer
			}
		}
		// a click-to-use object: the cursor its interaction derives (the mailbox envelope, else actionable)
		if (const auto* interaction = object_interaction(hovered_object_id()); interaction != nullptr)
		{
			return object_cursor_frame(*interaction);
		}
		// hovering a ground item (and not a creature): the grab hand, animating between its two frames
		if (is_hovering_ground_item())
		{
			return m_grab_anim_timer < grab_anim_frame_interval ? cursor_frame_grab_1 : cursor_frame_grab_2;
		}
		return cursor_frame_default;
	}

	bool in_game_screen::is_hovering_ground_item() const
	{
		if (m_phase != phase::entered)
		{
			return false;
		}
		if (m_dialogs.point_over_any_open_window(m_context))
		{
			return false; // the cursor is over a window, not the world - no grab affordance through it
		}
		const game::tile_coord tile = tile_at_screen(m_context.mouse_x, m_context.mouse_y);
		for (const auto& [instance_id, item] : m_ground_items)
		{
			if (item.tile_x == tile.x && item.tile_y == tile.y)
			{
				return true;
			}
		}
		return false;
	}

	bool in_game_screen::cursor_centered() const
	{
		// centre-anchor only the grab-hand frames (their two frames differ in size, so a top-left anchor would
		// make the hand jump between them); every other cursor keeps the pointer's top-left tip anchor.
		const int frame = cursor_frame();
		return frame == cursor_frame_grab_1 || frame == cursor_frame_grab_2;
	}

	float in_game_screen::overlay_scale() const
	{
		return static_cast<float>(m_context.target.ui_width()) / static_cast<float>(native_width);
	}

	float in_game_screen::world_text_scale() const
	{
		// Uniform on purpose (the vertical ratio on both axes), so text stays square in the stretch aspect.
		return hb::client::world_text_scale(m_camera_zoom);
	}

	bool in_game_screen::ground_names_visible() const
	{
		// hold mode: visible only while Alt is held. toggle mode: a latched flag flipped on each Alt press.
		return m_context.game.ground_names == ground_names_mode::toggle ? m_ground_names_toggled
		                                                                 : m_context.alt_down;
	}

	void in_game_screen::draw_ground_item_labels(renderer& target)
	{
		if (!ground_names_visible())
		{
			return;
		}
		const float zoom = m_camera_zoom;
		const float overlay_scale = this->overlay_scale();
		const float world_scale = world_text_scale();
		// The pinned face carries the logical metrics; the atlas is baked at the world scale. Resolved once.
		font& label_font = m_context.font_regular;
		font& draw_font = m_context.fonts.at(font_face::body, label_font.get_pixel_height(), world_scale);
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();

		std::unordered_map<std::uint32_t, tile_label> tiles;
		for (const auto& [instance_id, gi] : m_ground_items)
		{
			// HB-0340: the same tile-against-view cull the item's icon takes, so a label never outlives its icon
			const rect cell{origin_x + gi.tile_x * tile_pixels, origin_y + gi.tile_y * tile_pixels, tile_pixels,
			                tile_pixels};
			if (!reaches_view(cell, ground_item_cull_margin_pixels))
			{
				continue;
			}
			const std::uint32_t key = pack_tile(gi.tile_x, gi.tile_y);
			tile_label& slot = tiles[key];
			slot.count += 1;
			if (slot.top == nullptr || gi.z > slot.top->z)
			{
				slot.top = &gi;
			}
		}
		for (const auto& [key, slot] : tiles)
		{
			if (slot.top == nullptr)
			{
				continue;
			}
			// the item name, localized through the content cache (key 'item.<internal>.name'); falls back to the
			// raw internal name until the cache delivers it (.claude/design/plans/partial/cache-system.md).
			std::string text = m_context.content.localization().resolve(
				hb::shared::game::localization::ns_item, slot.top->item_name,
				hb::shared::game::localization::field_name, slot.top->item_name);
			if (text.empty())
			{
				continue;
			}
			if (slot.count > 1)
			{
				text += ground_label_stack_ellipsis;
			}
			// A world distance above the tile centre, so the label holds its place at any zoom.
			const int world_cx = slot.top->tile_x * tile_pixels + tile_pixels / 2;
			const int world_cy = slot.top->tile_y * tile_pixels + tile_pixels / 2;
			const float center_x = static_cast<float>(m_camera.to_screen_x(world_cx)) / zoom * overlay_scale;
			const float top_y = static_cast<float>(m_camera.to_screen_y(world_cy)) / zoom
			    - static_cast<float>(ground_label_gap_pixels) * world_scale;
			// measured through the atlas it is DRAWN from, so a centred label centres on exactly what lands
			const float x =
				center_x - static_cast<float>(draw_font.measure_text(text)) * world_scale / 2.0f;
			draw_font.draw_text_scaled(target, text, x + 1.0f, top_y + 1.0f, world_scale, creature_name_shadow);
			draw_font.draw_text_scaled(target, text, x, top_y, world_scale, ground_label_color);
		}
	}

	bool in_game_screen::say_anchor(std::uint32_t speaker_id, double extra_seconds, float& center_x,
	                                float& foot_y)
	{
		// The speaker must be visible; the local player's own bubble takes this path.
		const game::entity* subject = nullptr;
		if (speaker_id != 0 && speaker_id == m_player.id())
		{
			subject = &m_player;
		}
		else if (const auto found = m_remote_entities.find(speaker_id); found != m_remote_entities.end())
		{
			subject = found->second.sim.get();
		}
		if (subject == nullptr)
		{
			return false; // we do not know this entity: no bubble (.claude/design/plans/completed/chat_system.md)
		}
		// the INTERPOLATED foot position, so the bubble slides with the sprite rather than snapping from
		// tile to tile; say_bubble_foot_offset lifts the text off it to where the original put it
		entity_overlay_anchor(*subject, extra_seconds, center_x, foot_y);
		return true;
	}

	void in_game_screen::entity_overlay_anchor(const game::entity& subject, double extra_seconds,
	                                           float& center_x, float& foot_y) const
	{
		// The same expression the sprite is placed with, so overlays cannot drift from their art.
		const world_point foot = entity_render_center(subject, extra_seconds, tile_pixels);
		// to_screen_x/zoom is a 640-logical x; the world fills the window, so scale it to the UI width to
		// keep the overlay over the entity in widescreen (identity at 4:3 / letterbox, ui_width == 640)
		center_x = static_cast<float>(m_camera.to_screen_x(foot.x)) / m_camera_zoom * overlay_scale();
		foot_y = static_cast<float>(m_camera.to_screen_y(foot.y)) / m_camera_zoom;
	}

	void in_game_screen::draw_entity_overlays(renderer& target, double extra_seconds)
	{
		const float zoom = m_camera_zoom;
		// Everything drawn here is a world object and scales with the world.
		const float world_scale = world_text_scale();

		// The frame's pick: only its name is shown, for players and corpses too.

		// The hovered entity's nameplate below it: line 1 the name (red for a criminal), line 2 the faction.
		font& label_font = m_context.font_regular;
		if (m_hovered_creature_id != 0)
		{
			const auto found = m_remote_entities.find(m_hovered_creature_id);
			if (found != m_remote_entities.end())
			{
				const game::entity& subject = *found->second.sim;
				const bool subject_is_player = !found->second.is_creature;
				// line 1's text, masked or not. Resolved by the same helper the agent-bridge probe reports
				// through, so what a harness asserts and what a player reads cannot drift apart.
				const std::string name = plate_name_of(found->second);
				if (!name.empty())
				{
					const float line_height = static_cast<float>(label_font.get_line_height());
					const float name_scale =
						std::max(0.5f, (line_height - name_font_reduction_pixels) / line_height);
					// The plate is a world object, so its reduction multiplies by the world scale.
					const float plate_scale = name_scale * world_scale;
					// Take the atlas baked at exactly plate_scale; the metrics stay in logical units.
					font& plate_font =
						m_context.fonts.at(font_face::body, label_font.get_pixel_height(), plate_scale);
					const float scaled_line =
						line_height * plate_scale + static_cast<float>(nameplate_line_gap_pixels) * world_scale;
					// The same anchor as the say bubble; the drop below the foot is a world distance.
					float center_x = 0.0f;
					float foot_y = 0.0f;
					entity_overlay_anchor(subject, extra_seconds, center_x, foot_y);
					const float top_y = foot_y + static_cast<float>(creature_name_gap_pixels) * world_scale;

					// a centered, shadowed line helper
					const auto draw_line = [&](const std::string& text, float y, color tint)
					{
						const float x =
							center_x - static_cast<float>(plate_font.measure_text(text)) * plate_scale / 2.0f;
						plate_font.draw_text_scaled(target, text, x + 1.0f, y + 1.0f, plate_scale,
						                            creature_name_shadow);
						plate_font.draw_text_scaled(target, text, x, y, plate_scale, tint);
					};

					// The whole plate comes from one identity, so Illusion (#80 / #90) cannot mix honest and lying
					// parts.
					const game::combatant_identity displayed = viewed_identity_of(subject, subject_is_player);

					// line 1: the name - white, or red for a flagged criminal player
					const bool is_criminal = subject_is_player && displayed.criminal_count > 0;
					draw_line(name, top_y, is_criminal ? name_line_criminal : name_line_color);

					// Line 2, the allegiance: under `disguises_factions` 1999's grey "(Unknown)" (Game.cpp:29124),
					// which is the whole of Confusion. The text comes from one helper; only the colour is decided here.
					const std::string allegiance = plate_allegiance_of(subject, subject_is_player);
					if (illusion_disguises_factions())
					{
						draw_line(allegiance, top_y + scaled_line, name_color_unknown);
					}
					else
					{
						// The honest line follows the faction, not the keeper rule: a shopkeeper reads neutral blue.
						game::combatant_identity target_identity = displayed;
						target_identity.invulnerable = false;
						const game::relationship rel =
							game::compute_relationship(identity_of(m_player, true), target_identity);
						const color faction_color = rel == game::relationship::enemy      ? name_color_enemy
						                            : rel == game::relationship::friendly ? name_color_friendly
						                                                                  : name_color_neutral;
						draw_line(allegiance, top_y + scaled_line, faction_color);
					}
				}
			}
		}

		// Floating damage numbers: pop in, rise and fade; the face and size follow the 1999 tiers.
		// Each is a world object, so its size, gap and rise scale with the world.
		for (const damage_number& number : m_damage_numbers)
		{
			const double age = number.age_seconds;
			const double life_t = std::clamp(age / damage_number_lifetime_seconds, 0.0, 1.0);

			// the face and the size come from the one helper the column's own measurements used at spawn, so
			// what is drawn is exactly what was measured (a SPLASH figure is its direct figure scaled down, floored at the small tier)
			const readout_style style =
				damage_number_style(number.amount, !number.label.empty(), number.splash);
			const double value_scale = style.scale;

			// pop: scale up from small with a slight overshoot over the first instant, then hold at full size
			double scale = value_scale;
			if (age < damage_number_pop_seconds)
			{
				const double p = age / damage_number_pop_seconds;
				scale = value_scale * (damage_number_pop_start_scale +
				                       (1.0 - damage_number_pop_start_scale) * ease_out_back(p));
			}
			// Rise only after popping, on damage_number_rise_at, the same curve the slot search reads.
			const double rise = damage_number_rise_at(age) * world_scale;
			// fade: hold near full (the original numbers were slightly alpha-blended), then fade over the tail
			double alpha_fraction = 1.0;
			if (life_t > damage_number_fade_start)
			{
				alpha_fraction = 1.0 - (life_t - damage_number_fade_start) / (1.0 - damage_number_fade_start);
			}
			const auto alpha = static_cast<std::uint8_t>(
				std::lround(damage_number_base_alpha * std::clamp(alpha_fraction, 0.0, 1.0)));

			// 640-logical x scaled to the UI width so the number sits over the entity in the filled widescreen
			// world (identity at 4:3 / letterbox); the vertical (480) is unchanged
			const float center_x = static_cast<float>(m_camera.to_screen_x(number.world_x)) / zoom * overlay_scale();
			const float head_y = static_cast<float>(m_camera.to_screen_y(number.world_y)) / zoom;
			// a LABEL ("Resisted") replaces the figure outright - a resisted payload has no number to show. A
			// heal (HP gain) reads green "+N"; damage reads the original "-Npts".
			const std::string text = !number.label.empty()
			                             ? number.label
			                             : damage_readout_text(number.amount, number.is_heal);
			// the world's scale folded into the animated one: the pop and the resting size are both world
			// measurements, so the whole readout is drawn at this
			const float draw_scale = static_cast<float>(scale) * world_scale;
			// The atlas resolves at the resting density, never per frame.
			font& draw_font = m_context.fonts.at(style.face, style.base->get_pixel_height(),
			                                     static_cast<float>(value_scale) * world_scale);
			// measured through the atlas it is DRAWN from, so the readout centres on exactly what lands
			const float text_w = static_cast<float>(draw_font.measure_text(text)) * draw_scale;
			const float text_h = static_cast<float>(draw_font.get_line_height()) * draw_scale;
			// The number's bottom sits a gap above the head plus its column slot (fixed at spawn).
			const float stack_rise = number.stack_offset * world_scale;
			const float bottom_y = head_y
			    - static_cast<float>(damage_number_head_gap_pixels) * world_scale
			    - stack_rise
			    - static_cast<float>(rise);
			// The column's side shift uses world_scale, not overlay_scale, since it is a text-shaped offset.
			const float side_shift =
				number.column == readout_column::centre
					? 0.0f
					: number.side_offset * world_scale * (number.column == readout_column::left ? -1.0f : 1.0f);
			const float draw_x = center_x + side_shift - text_w / 2.0f;
			const float draw_y = bottom_y - text_h;
			// A spell's number takes its element's ink; from_spell decides, not the element (0 is Magic, 4.73b).
			// Heals are always green (user, 2026-09-06), words always neutral (spells.md 4.75).
			const color base_col =
				number.is_heal ? heal_number_color
				               : (!number.label.empty() ? spell_word_color
				                                        : (number.from_spell ? ui_colors::element_color(number.element)
				                                                             : damage_number_color));
			const color fill{base_col.r, base_col.g, base_col.b, alpha};
			const color shadow{0, 0, 0, static_cast<std::uint8_t>(alpha / 2)};
			draw_font.draw_text_scaled(target, text, draw_x + 1.0f, draw_y + 1.0f, draw_scale, shadow);
			draw_font.draw_text_scaled(target, text, draw_x, draw_y, draw_scale, fill);
		}
	}

	void in_game_screen::update_damage_numbers(double step_seconds)
	{
		for (damage_number& number : m_damage_numbers)
		{
			number.age_seconds += step_seconds;
		}
		std::erase_if(m_damage_numbers, [](const damage_number& number)
		{
			return number.age_seconds >= damage_number_lifetime_seconds;
		});
	}

	in_game_screen::readout_style in_game_screen::damage_number_style(int amount, bool has_label,
	                                                                  bool splash) const
	{
		// The one place face and size are chosen for the draw and both measures.
		const readout_tier tier = damage_number_tier(amount, has_label);
		readout_style style;
		if (tier == readout_tier::small)
		{
			style.base = &m_context.font_overlay_small;
			style.face = font_face::overlay_small;
		}
		else
		{
			// One pinned combat face serves both tiers: the scale is the tier's height over the pinned height.
			style.base = &m_context.font_combat;
			style.face = font_face::combat;
			const float tier_height =
				tier == readout_tier::big ? damage_number_big_height : damage_number_medium_height;
			const float pinned_height = style.base->get_pixel_height();
			style.scale = pinned_height > 0.0f ? static_cast<double>(tier_height / pinned_height) : 1.0;
		}
		if (!splash)
		{
			return style;
		}
		style.scale *= damage_number_splash_scale;
		// Floor a splash figure at the small tier, so it is never too small to read nor taller than its direct figure.
		const double floor_height = static_cast<double>(m_context.font_overlay_small.get_line_height());
		const double line_height = static_cast<double>(style.base->get_line_height());
		if (line_height > 0.0 && line_height * style.scale < floor_height)
		{
			style.scale = floor_height / line_height;
		}
		return style;
	}

	in_game_screen::readout_tier in_game_screen::damage_number_tier(int amount, bool has_label)
	{
		if (has_label)
		{
			return readout_tier::medium;
		}
		if (amount >= damage_number_big_threshold)
		{
			return readout_tier::big;
		}
		return amount >= damage_number_medium_threshold ? readout_tier::medium : readout_tier::small;
	}

	float in_game_screen::damage_number_height(int amount, bool has_label, bool splash) const
	{
		// The draw's own face and size, so the measured height is the drawn height.
		const readout_style style = damage_number_style(amount, has_label, splash);
		return static_cast<float>(static_cast<double>(style.base->get_line_height()) * style.scale);
	}

	float in_game_screen::damage_number_half_width(std::string_view text, const readout_style& style) const
	{
		// Measured on the base face at density 1: a logical, zoom-independent width.
		return static_cast<float>(static_cast<double>(style.base->measure_text(text)) * style.scale * 0.5);
	}

	float in_game_screen::next_damage_stack_offset(std::uint32_t anchor_id, readout_column column,
	                                               float height) const
	{
		// The lowest row free right now: walk up past readouts overlapping at their live, risen extent.
		float candidate = 0.0f;
		// Each pass can only push the candidate UP, and it never returns to a readout it has already cleared,
		// so one pass per live number is a hard bound on the sweep - and the live set is a handful.
		bool pushed = true;
		for (std::size_t pass = 0; pass < m_damage_numbers.size() && pushed; ++pass)
		{
			pushed = false;
			for (const damage_number& number : m_damage_numbers)
			{
				// Same target and same column only; splash hits never push direct ones up.
				if (number.anchor_id != anchor_id || number.column != column)
				{
					continue;
				}
				const float bottom =
					number.stack_offset + static_cast<float>(damage_number_rise_at(number.age_seconds));
				const float top = bottom + number.height;
				// a plain box overlap on the one axis a column has; the gap is the clearance applied when
				// moving up, never a widening of the test (see damage_number_stack_gap_pixels)
				if (candidate < top && bottom < candidate + height)
				{
					candidate = top + static_cast<float>(damage_number_stack_gap_pixels);
					pushed = true;
				}
			}
		}
		if (candidate <= 0.0f)
		{
			return 0.0f; // the base row was free: this readout sits at the head gap, exactly as before
		}
		// The depth cap: each column capped at the height of its own max rows of big-tier figures.
		const float tallest =
			damage_number_height(damage_number_big_threshold, false, column != readout_column::centre);
		const float cap = (damage_number_stack_max_rows - 1)
		                  * (tallest + static_cast<float>(damage_number_stack_gap_pixels));
		return std::min(candidate, cap);
	}

	void in_game_screen::place_splash_readout(std::uint32_t anchor_id, std::string_view text,
	                                          const readout_style& style, float height,
	                                          readout_column& column, float& side_offset) const
	{
		// The side is whichever answers lowest, ties left: alternates L/R under simultaneous hits, no stored state.
		const float left_slot = next_damage_stack_offset(anchor_id, readout_column::left, height);
		const float right_slot = next_damage_stack_offset(anchor_id, readout_column::right, height);
		column = left_slot <= right_slot ? readout_column::left : readout_column::right;
		// Centre-to-centre: half the reference figure, the clearance, and half this figure's own width.
		const readout_style centre_style =
			damage_number_style(damage_number_centre_reference_amount, false, false);
		const float centre_half = damage_number_half_width(
			damage_readout_text(damage_number_centre_reference_amount, false), centre_style);
		side_offset = centre_half + static_cast<float>(damage_number_splash_side_gap_pixels)
		              + damage_number_half_width(text, style);
	}

	void in_game_screen::spawn_damage_number(std::uint32_t anchor_id, int amount, double foot_world_x,
	                                         double foot_world_y, bool is_heal)
	{
		damage_number number;
		number.amount = amount;
		number.world_x = foot_world_x;
		number.world_y = foot_world_y;
		number.is_heal = is_heal;
		number.anchor_id = anchor_id;
		// always the CENTRE column: a melee blow and a pool push have no splash footprint to be at the edge of
		number.height = damage_number_height(amount, false, false);
		number.stack_offset = next_damage_stack_offset(anchor_id, number.column, number.height);
		m_damage_numbers.push_back(number);
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_damage, "damage_number", [&](journal_fields& fields)
		{
			fields.add("amount", amount)
				.add("heal", is_heal)
				.add("x", foot_world_x)
				.add("y", foot_world_y)
				.add("anchor", anchor_id)
				.add("stack_offset", m_damage_numbers.back().stack_offset)
				.add("height", m_damage_numbers.back().height);
		});
#endif
	}

	void in_game_screen::spawn_spell_number(std::uint32_t anchor_id, int amount, double foot_world_x,
	                                        double foot_world_y, bool from_spell,
	                                        hb::shared::game::damage_element element, std::string label,
	                                        bool is_heal, bool splash)
	{
		damage_number number;
		number.amount = amount;
		number.world_x = foot_world_x;
		number.world_y = foot_world_y;
		number.from_spell = from_spell;
		number.element = element;
		// is_heal picks the "+N" wording (measured 2026-09-06: a spell heal drew "-17pts").
		number.is_heal = is_heal;
		number.label = std::move(label);
		number.anchor_id = anchor_id;
		number.splash = splash;
		const bool has_label = !number.label.empty();
		number.height = damage_number_height(amount, has_label, splash);
		// A splash figure leaves the centre column whatever it says; a local splash heal draws via entity_hp.
		if (splash)
		{
			// the text the SIDE OFFSET is measured from is the text that will be drawn, so a wide word
			// ("Resisted") is pushed clear by its own width rather than by a figure's
			const std::string measured = has_label ? number.label : damage_readout_text(amount, is_heal);
			place_splash_readout(anchor_id, measured, damage_number_style(amount, has_label, true),
			                     number.height, number.column, number.side_offset);
		}
		number.stack_offset = next_damage_stack_offset(anchor_id, number.column, number.height);
		m_damage_numbers.push_back(number);
#ifdef DEF_CLAUDE_TESTING
		// the SAME journal event as a melee number, with the two spell-only fields added: an agent draining
		// visual.damage reads one stream for both, rather than having to know which kind of blow it was
		journal_record(journal_channel::visual_damage, "damage_number", [&](journal_fields& fields)
		{
			fields.add("amount", m_damage_numbers.back().amount)
				.add("heal", is_heal)
				.add("x", foot_world_x)
				.add("y", foot_world_y)
				.add("from_spell", from_spell)
				.add("element", static_cast<int>(element))
				.add("label", m_damage_numbers.back().label)
				.add("anchor", anchor_id)
				.add("stack_offset", m_damage_numbers.back().stack_offset)
				.add("height", m_damage_numbers.back().height)
				// the side columns' two measured outputs, so an agent draining visual.damage can check the
				// geometry (which side, how far out) without a screenshot
				.add("splash", splash)
				.add("column", m_damage_numbers.back().column == readout_column::left
				                   ? "left"
				                   : (m_damage_numbers.back().column == readout_column::right ? "right"
				                                                                              : "centre"))
				.add("side_offset", m_damage_numbers.back().side_offset);
		});
#endif
	}

	const remote_entity* in_game_screen::remote_of(std::uint32_t object_id) const
	{
		const auto found = m_remote_entities.find(object_id);
		return found != m_remote_entities.end() ? &found->second : nullptr;
	}

	cursor_pick in_game_screen::pick_at(int logical_x, int logical_y)
	{
		// re-fit the cursor from the UI's 4:3 letterbox into the world's aspect (a no-op unless widescreen),
		// then scale into the world view (native pixels) the entities draw in
		m_context.target.map_ui_to_world(logical_x, logical_y, logical_x, logical_y);
		const int cursor_view_x = static_cast<int>(std::lround(logical_x * m_camera_zoom));
		const int cursor_view_y = static_cast<int>(std::lround(logical_y * m_camera_zoom));

		// Identify: every streamed entity is a candidate; attackability is a separate verdict below.
		const remote_entity* best = nullptr;
		int best_depth = std::numeric_limits<int>::min();
		std::uint32_t best_id = 0;
		for (const auto& entry : m_remote_entities)
		{
			const remote_entity& remote = entry.second;
			if (remote.sim == nullptr)
			{
				continue;
			}
			const game::entity& subject = *remote.sim;
			// hit-test against the position the entity is drawn at (sub-frame interpolation off is close
			// enough - the >= 5px margin absorbs the sub-pixel lag even for a running player)
			const world_point foot = entity_render_center(subject, 0.0, tile_pixels);
			const int rel_x = cursor_view_x - m_camera.to_screen_x(foot.x);
			const int rel_y = cursor_view_y - m_camera.to_screen_y(foot.y);
			// The kind picks the mask's art: a player's display_id 0 is a real creature id.
			if (!m_hitmask.hit_test(subject, !remote.is_creature, rel_x, rel_y, creature_hit_margin_pixels))
			{
				continue;
			}
			// the topmost in draw order (greater tile y, then x, draws last / on top) wins an overlap
			const int depth = subject.tile_y() * depth_tile_stride + subject.tile_x();
			if (depth > best_depth)
			{
				best_depth = depth;
				best = &remote;
				best_id = entry.first;
			}
		}

		cursor_pick pick;
		if (best == nullptr)
		{
			return pick;
		}
		pick.id = best_id;
		pick.is_player = !best->is_creature;
		pick.dead = best->dead;
		pick.identifiable = true;
		pick.attackable = attackable_target(*best);
		pick.interactable = npc_interactable(*best);
		return pick;
	}

	void in_game_screen::update_cursor_pick()
	{
		m_cursor_pick = pick_at(m_context.mouse_x, m_context.mouse_y);
		m_cursor_self = self_pick_at(m_context.mouse_x, m_context.mouse_y, m_cursor_pick);
		m_hovered_creature_id = m_cursor_pick.id;
		// our own drawn body and an open window both sit in front of any object
		const bool object_covered =
			m_cursor_self.on_sprite || m_dialogs.point_over_any_open_window(m_context);
		m_cursor_object_id =
			object_covered ? 0 : object_at(m_context.mouse_x, m_context.mouse_y, object_pick_filter::interactive);
	}

	bool in_game_screen::tile_walkable(int tile_x, int tile_y) const
	{
		// terrain rule (shared with the server) AND not occupied by another entity, so a per-step re-validate
		// never marches the player onto a tile the server would reject as occupied
		return m_map.is_passable(tile_x, tile_y) && !tile_entity_occupied(tile_x, tile_y);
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

	bool in_game_screen::tile_entity_occupied(int tile_x, int tile_y) const
	{
		// Any other live entity on the tile, the occupancy the server's move validation uses.
		for (const auto& entry : m_remote_entities)
		{
			if (entry.second.sim == nullptr || entry.second.dead)
			{
				continue; // a corpse does not block the tile, matching the server (1999 behavior)
			}
			const game::entity& other = *entry.second.sim;
			if (other.tile_x() == tile_x && other.tile_y() == tile_y)
			{
				return true;
			}
		}
		return false;
	}

	game::tile_coord in_game_screen::tile_at_screen(int screen_x, int screen_y) const
	{
		// UI-logical mouse -> the world's aspect -> zoomed world-view space.
		m_context.target.map_ui_to_world(screen_x, screen_y, screen_x, screen_y);
		const double world_x = m_camera.to_world_x(static_cast<int>(std::lround(screen_x * m_camera_zoom)));
		const double world_y = m_camera.to_world_y(static_cast<int>(std::lround(screen_y * m_camera_zoom)));
		return game::tile_coord{static_cast<int>(std::floor(world_x / tile_pixels)),
		                        static_cast<int>(std::floor(world_y / tile_pixels))};
	}

	void in_game_screen::face_cursor(int screen_x, int screen_y)
	{
		if (m_player_dead)
		{
			return; // dead: the corpse holds its dying pose until revive, and the server refuses a turn too
		}
		// turn to face the tile under the cursor, but only when it differs from the player's own tile
		const game::tile_coord at = tile_at_screen(screen_x, screen_y);
		if (at.x == m_player.tile_x() && at.y == m_player.tile_y())
		{
			return;
		}
		const auto facing = static_cast<std::uint8_t>(
			game::direction_to(m_player.tile_x(), m_player.tile_y(), at.x, at.y));
		if (facing == m_player.facing())
		{
			return; // already facing that way; a held right button would otherwise re-send it ten times a second
		}
		// Turn locally now; a refused facing is corrected by the server's entity_facing_changed.
		m_player.set_direction(facing);
		send_facing_change(facing);
	}

	// === ILLUSION (spells.md 4.50 items 25-28): a status on the victim changes what the victim sees ===
	// Read off the local player's own statuses: no packet and no per-observer fan-out (protocol.h).

	bool in_game_screen::local_status_flag_active(
		std::uint8_t hb::shared::net::status_effect_cache_row::* flag) const
	{
		for (const hb::shared::net::active_status_entry& live : m_player_statuses)
		{
			// An undelivered status contributes nothing: a cache miss must never invent a deception.
			if (const hb::shared::net::status_effect_cache_row* row =
			        m_context.content.status_effect_of(live.status_effect_id);
			    row != nullptr && (row->*flag) != 0)
			{
				return true;
			}
		}
		return false;
	}

	game::combatant_identity in_game_screen::viewed_identity_of(const game::entity& subject,
	                                                            bool is_player) const
	{
		game::combatant_identity id = identity_of(subject, is_player);
		if (!illusion_disguises_factions())
		{
			return id;
		}
		// The lie: the criminal brand is dropped and `team` overridden so every displayed read agrees.
		id.team = m_player.get_faction();
		id.criminal_count = 0;
		// It covers creatures too, as 1999's DrawNpcName did; the local player never reaches here.
		return id;
	}

	std::string in_game_screen::plate_name_of(const remote_entity& remote) const
	{
		if (!remote.is_creature)
		{
			// The masked name delivers the spell (legacy world 0106 `masks_identity`; 1999 wrote "?????", Game.cpp:29232).
			if (illusion_masks_identity())
			{
				return std::string(lang::get("world.nameplate_masked"));
			}
			return remote.display_name;
		}
		// Players only, as 1999's DrawObjectName. A creature's kind name comes from its template id,
		// falling back to the registry art name; a missing key shows the raw internal name.
		namespace loc = hb::shared::game::localization;
		std::string internal;
		if (const hb::shared::net::creature_cache_row* tmpl = m_context.content.creature_of(remote.creature_id))
		{
			internal = tmpl->internal_name;
		}
		else if (remote.sim != nullptr)
		{
			if (const game::entity_entry* registered =
			        m_context.entity_registry.entry_of(remote.sim->display_id()))
			{
				internal = registered->internal_name;
			}
		}
		if (internal.empty())
		{
			return {};
		}
		return m_context.content.localization().resolve(loc::ns_creature, internal, loc::field_name, internal);
	}

	std::string in_game_screen::plate_allegiance_of(const game::entity& subject, bool is_player) const
	{
		if (illusion_disguises_factions())
		{
			return std::string(lang::get("world.faction.unknown"));
		}
		const game::combatant_identity displayed = viewed_identity_of(subject, is_player);
		const game::engagement eng = is_player
		                                 ? static_cast<const game::player&>(subject).get_engagement()
		                                 : game::engagement::civilian;
		return faction_label(displayed.team, is_player, eng, is_player && displayed.criminal_count > 0);
	}

	const game::entity* in_game_screen::disguised_body(const game::player& subject, std::size_t slot)
	{
		while (slot >= m_disguise_pool.size())
		{
			m_disguise_pool.push_back(std::make_unique<game::player>());
		}
		game::player& body = *m_disguise_pool[slot];
		// The pose is theirs, the look is yours: only look() is replaced, never the status treatment.
		body = subject;
		body.look() = m_player.look();
		return &body;
	}

	game::tile_coord in_game_screen::illusion_mirror_goal(game::tile_coord goal) const
	{
		if (!illusion_inverts_movement())
		{
			return goal;
		}
		// Reflect the goal through the player; a held drag re-mirrors every repath, so the victim flees.
		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		return game::tile_coord{player_x + (player_x - goal.x), player_y + (player_y - goal.y)};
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
		}
		m_teleport_smoke.advance(frame_seconds, m_camera.origin_x(), m_camera.origin_y(), m_camera.view_width(),
		                         m_camera.view_height());
	}

	bool in_game_screen::teleport_ground_depth(const renderer& target, ground_cover cover, ground_depth& depth) const
	{
		// only against an occluder stamp drawn this frame; otherwise the smoke draws unmasked, as before HB-0355
		if (!m_teleport_smoke_tested || !target.ground_depth_available())
		{
			return false;
		}
		depth = ground_depth{};
		depth.cover = cover;
		return true;
	}

	void in_game_screen::draw_teleport_smoke_over(renderer& target, const walk_behind_occluder& occluder,
	                                              bool light_layer)
	{
		ground_depth depth;
		if (!teleport_ground_depth(target, ground_cover::over_art, depth))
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
			m_teleport_smoke.draw_light_glow_over(target, m_camera.origin_x(), m_camera.origin_y(),
			                                      m_camera.view_width(), m_camera.view_height(), depth, front);
			return;
		}
		m_teleport_smoke.draw_over_art(target, m_camera.origin_x(), m_camera.origin_y(), m_camera.view_width(),
		                               m_camera.view_height(), depth, front);
	}

	void in_game_screen::issue_move_to(int tile_x, int tile_y)
	{
		if (m_player_dead)
		{
			return; // dead: immovable until revive
		}
		if (m_warp_fade != warp_fade::none)
		{
			return; // locked during a teleport fade (covers click-to-move, which calls this directly)
		}
		// Moving cancels the cast (spells.md 4.35b), on the intent, exactly as the server does.
		if (has_cancellable_cast())
		{
			cancel_armed_cast();
		}
		if (m_cast_lock_seconds > 0.0)
		{
			return; // locked while a purely LOCAL cast (the dev Magic page) streams its visuals out
		}
		// A move onto our own tile is a stop: clear the goal so the walk pose cannot linger.
		if (tile_x == m_player.tile_x() && tile_y == m_player.tile_y())
		{
			m_has_move_goal = false;
			m_path.clear();
			m_path_index = 0;
			if (m_player.is_moving())
			{
				m_player.start_rest();
			}
#ifdef DEF_CLAUDE_TESTING
			m_agent_walk_outcome = agent_walk_outcome::here;
			agent_walk_end("new_order");
#endif
			return;
		}
		m_move_goal = game::tile_coord{tile_x, tile_y};
		m_has_move_goal = true;
		// Route around live occupants; corpses are skipped, as the server walks over them.
		std::unordered_set<std::uint32_t> occupied;
		occupied.reserve(m_remote_entities.size());
		for (const auto& entry : m_remote_entities)
		{
			if (entry.second.sim == nullptr || entry.second.dead)
			{
				continue;
			}
			occupied.insert(pack_tile(entry.second.sim->tile_x(), entry.second.sim->tile_y()));
		}
		const map_passability map(m_map, occupied);
		const game::tile_coord start{m_player.tile_x(), m_player.tile_y()};
		m_path_index = 0;
		if (m_teleport_tiles.empty())
		{
			m_path = game::find_path(map, start, m_move_goal);
#ifdef DEF_CLAUDE_TESTING
			agent_walk_ordered();
#endif
			return;
		}
		// HB-0348: stepping on a teleport always warps, so a route crosses none but the goal's own cluster
		const std::unordered_set<std::uint32_t> goal_cluster = teleport_cluster_at(m_move_goal);
		const teleport_avoiding_passability avoiding(map, m_teleport_tiles, goal_cluster);
		std::vector<game::tile_coord> path = game::find_path(avoiding, start, m_move_goal);
		if (!path.empty() && path.back() == m_move_goal)
		{
			m_path = std::move(path);
#ifdef DEF_CLAUDE_TESTING
			agent_walk_ordered();
#endif
			return;
		}
		// Short of the goal: if the open map gets strictly nearer, only a teleport stood between, so refuse rather
		// than walk part-way or through it. Otherwise the goal is out of reach anyway: walk as near as is safe.
		const auto octile = [](game::tile_coord from, game::tile_coord to)
		{
			const int dx = std::abs(from.x - to.x);
			const int dy = std::abs(from.y - to.y);
			return game::path_cost_diagonal * std::min(dx, dy)
			       + game::path_cost_orthogonal * (std::max(dx, dy) - std::min(dx, dy));
		};
		const std::vector<game::tile_coord> open_path = game::find_path(map, start, m_move_goal);
		const game::tile_coord safe_end = path.empty() ? start : path.back();
		const game::tile_coord open_end = open_path.empty() ? start : open_path.back();
		if (octile(open_end, m_move_goal) < octile(safe_end, m_move_goal))
		{
			refuse_move(m_move_goal);
			return;
		}
		m_path = std::move(path);
#ifdef DEF_CLAUDE_TESTING
		agent_walk_ordered();
#endif
	}

	std::unordered_set<std::uint32_t> in_game_screen::teleport_cluster_at(game::tile_coord tile) const
	{
		std::unordered_set<std::uint32_t> cluster;
		const std::uint32_t first = pack_tile(tile.x, tile.y);
		if (!m_teleport_tiles.contains(first))
		{
			return cluster;
		}
		// a flood over the 8 neighbours; clusters are a handful of tiles (18 at most, measured 2026-10-05)
		std::vector<game::tile_coord> frontier{tile};
		cluster.insert(first);
		while (!frontier.empty())
		{
			const game::tile_coord current = frontier.back();
			frontier.pop_back();
			for (int index = 0; index < game::path_neighbour_count; ++index)
			{
				const game::tile_coord next{current.x + game::path_neighbour_dx[index],
				                            current.y + game::path_neighbour_dy[index]};
				if (next.x < 0 || next.y < 0)
				{
					continue;
				}
				const std::uint32_t key = pack_tile(next.x, next.y);
				if (m_teleport_tiles.contains(key) && cluster.insert(key).second)
				{
					frontier.push_back(next);
				}
			}
		}
		return cluster;
	}

	void in_game_screen::refuse_move(game::tile_coord goal)
	{
		m_path.clear();
		m_path_index = 0;
		// a step in flight still lands: the arrival check settles it into the stand pose at the tile boundary
		m_has_move_goal = m_player.is_moving();
		hb::log::info("move to ({},{}) refused: only a teleport leads there", goal.x, goal.y);
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "move_refused", [&](journal_fields& fields)
		{
			fields.add("from_x", m_player.tile_x())
				.add("from_y", m_player.tile_y())
				.add("goal_x", goal.x)
				.add("goal_y", goal.y)
				.add("reason", "teleport_route");
		});
		// the refused order closes any walk in flight, then answers its own follower as a walk_stopped
		m_agent_walk_outcome = agent_walk_outcome::refused;
		if (m_agent_walk.active && !(m_agent_walk.goal == goal))
		{
			agent_walk_end("new_order");
		}
		m_agent_walk.active = true;
		m_agent_walk.goal = goal;
		m_agent_walk.map = m_map_name;
		agent_walk_end("refused");
#endif
	}

	void in_game_screen::advance_along_path()
	{
		// dead: no stepping until revive (the body holds its dying pose; the server also rejects moves)
		if (m_player_dead)
		{
			return;
		}
		// staggered by a hit: no stepping while the flinch plays (the queued path resumes once it ends; the
		// server also rejects moves during this window)
		if (m_player_flinch_seconds > 0.0)
		{
			return;
		}
		// casting: no stepping while a spell cast streams out - the caster stays put for its cast_length
		if (m_cast_lock_seconds > 0.0)
		{
			return;
		}
		// nor while a cast is winding up - the caster is committed until the charge completes
		if (is_charging_spell())
		{
			return;
		}
		// A step is ready once the render slide has finished (move_progress() is 1.0 when there is none).
		const bool slide_done = m_player.move_progress() >= 1.0;
		if (m_path_index >= m_path.size())
		{
			// arrived: stop walking once the final slide of a commanded move completes. Gated on an active
			// move goal so this never interferes with other drivers of the player (e.g. the autowalk test).
			if (m_has_move_goal && slide_done && m_player.is_moving())
			{
				m_player.start_rest(); // settle into the current stance's stand pose (combat keeps combat)
				m_has_move_goal = false;
			}
			return;
		}
		if (!slide_done)
		{
			return;
		}
		// HB-0354: no new step while a swing plays, the server's stagger runs, or the post-action hold counts down;
		// the path is kept, so the walk resumes on this tile once the gate clears
		if (movement_gate() != move_gate::none)
		{
			return;
		}
		// The original's right-click stop: halt at this tile boundary while the right button is held.
		if (m_right_held)
		{
			m_player.start_rest(); // settle into the current stance's stand pose (combat keeps combat)
			m_path.clear();
			m_path_index = 0;
			m_has_move_goal = false;
			return;
		}
		// networked: do not predict further ahead than the in-flight window allows
		if (m_networked && m_unconfirmed_moves >= max_in_flight_moves)
		{
			return;
		}

		const game::tile_coord next = m_path[m_path_index];
		if (!tile_walkable(next.x, next.y))
		{
			// proactive re-validate: the next tile is no longer walkable - re-path from here to the goal
			if (m_has_move_goal)
			{
				issue_move_to(m_move_goal.x, m_move_goal.y);
			}
			else
			{
				m_path.clear();
				m_path_index = 0;
			}
			return;
		}

		const int from_x = m_player.tile_x();
		const int from_y = m_player.tile_y();
		const game::direction dir = game::direction_from_delta(next.x - from_x, next.y - from_y);
		// Run is decided at the tile boundary (shift or Ctrl+R); out of stamina a networked player walks, as the server
		// does.
		const bool running = (m_context.shift_down || m_context.game.run_toggle) &&
		                     (!m_networked || m_vitals.sp > 0);
		m_player.start_move(dir, running); // predict immediately (optimistic)
		if (running)
		{
			// A run kicks dust off the tile being left, alternating feet (1999: Game.cpp:5787); never suppressed by a
			// status.
			m_run_dust_left_foot = !m_run_dust_left_foot;
			const double foot = m_run_dust_left_foot ? -run_dust_foot_offset : run_dust_foot_offset;
			const std::string_view kicked = m_weather.weather01() > run_wet_ground_threshold
			                                    ? run_splash_effect  // wet ground splashes instead
			                                    : run_dust_effect;
			m_effects.spawn_once(kicked, from_x * tile_pixels + tile_pixels / 2.0 + foot,
			                     from_y * tile_pixels + tile_pixels / 2.0, m_context.target,
			                     m_context.archives);
		}
		++m_path_index;
#ifdef DEF_CLAUDE_TESTING
		// a DELTA, at the tile boundary where the step is decided - not a per-frame position snapshot,
		// which would fill the ring in seconds and say nothing get_state cannot
		journal_record(journal_channel::state_player, "player_moved", [&](journal_fields& fields)
		{
			fields.add("from_x", from_x)
				.add("from_y", from_y)
				.add("to_x", next.x)
				.add("to_y", next.y)
				.add("direction", static_cast<int>(dir))
				.add("running", running)
				.add("predicted", true);
		});
#endif
		if (m_networked)
		{
			send_move_request(from_x, from_y, next.x, next.y, dir, running);
		}

		// Stepping onto a teleport tile is the last step: truncate the queued path so nothing is rejected after it.
		if (m_teleport_tiles.contains(pack_tile(next.x, next.y)))
		{
			m_path.clear();
			m_path_index = 0;
			m_has_move_goal = false;
		}
	}

	void in_game_screen::send_move_request(int from_x, int from_y, int to_x, int to_y,
	                                       game::direction step_dir, bool running)
	{
		hb::shared::net::move_request request;
		request.sequence = m_move_sequence++;
		request.from_x = static_cast<std::int16_t>(from_x);
		request.from_y = static_cast<std::int16_t>(from_y);
		request.to_x = static_cast<std::int16_t>(to_x);
		request.to_y = static_cast<std::int16_t>(to_y);
		request.direction = static_cast<std::uint8_t>(step_dir);
		request.running = running ? 1 : 0;
		m_connection.queue(request.serialize());
		++m_unconfirmed_moves;
	}

	void in_game_screen::send_attack_request(std::uint32_t target_id, std::uint8_t attack_type,
	                                         std::uint8_t stance)
	{
		hb::shared::net::attack_request request;
		request.target_id = target_id;
		request.attack_type = attack_type;
		request.stance = stance;
		// Safe attack mode sampled at the swing (spells.md 4.58), through the melee sampler the cursor gates on.
		request.safe_attack = melee_safe_attack_armed() ? 1 : 0;
		m_connection.queue(request.serialize());
#ifdef DEF_CLAUDE_TESTING
		journal_attack_request(target_id, attack_type, request.safe_attack != 0);
#endif
	}

	void in_game_screen::send_inventory_move(std::uint64_t guid, int pos_x, int pos_y, int pos_z)
	{
		if (m_player_dead)
		{
			return; // no item actions while dead (the icon snaps back; the server also rejects it)
		}
		if (!m_networked)
		{
			return; // local test: the drag is kept in memory only, nothing to persist to
		}
		hb::shared::net::inventory_move_request request;
		request.guid = guid;
		request.pos_x = static_cast<std::int16_t>(pos_x);
		request.pos_y = static_cast<std::int16_t>(pos_y);
		request.pos_z = static_cast<std::uint8_t>(pos_z);
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_equip(std::uint64_t guid)
	{
		if (m_player_dead || !m_networked)
		{
			return; // no equipping while dead
		}
		// Gender gate: block a wrong-sex equip before it leaves the bag; the server enforces it too.
		for (const panel_item& item : m_owned_items)
		{
			if (item.guid == guid && !game::sex_can_wear(item.sex_restriction, m_player.look().sex))
			{
				hb::log::info("equip blocked: item '{}' is sex-restricted ({}) - wearer sex {}", item.name,
				              item.sex_restriction, static_cast<int>(m_player.look().sex));
				// A local notice: this refusal is decided here and never travels.
				show_local_notice("world.local_notice.wrong_sex");
				return;
			}
		}
		// broken gate: a 0-durability item is unusable until repaired (.claude/design/plans/completed/shop-dialog.md) - block it
		// up front like the sex restriction; the server enforces the same rule as the backstop.
		if (const panel_item* item = find_owned_item_by_guid(guid);
		    item != nullptr && item->max_durability > 0 && item->current_durability == 0)
		{
			hb::log::info("equip blocked: item '{}' is broken (0/{} durability)", item->name, item->max_durability);
			show_notice(hb::shared::net::notice_code::item_broken);
			return;
		}
		hb::shared::net::equip_request request;
		request.guid = guid;
		m_connection.queue(request.serialize());
		// Interface feedback for OUR OWN equip only - never for a remote player's. entity_equipment_updated
		// deliberately stays silent: you do not hear what other people put on.
		m_context.audio.play(sound_bindings::event("item_equip"));
	}

	void in_game_screen::send_unequip(std::uint64_t guid)
	{
		if (m_player_dead || !m_networked)
		{
			return; // no unequipping while dead
		}
		hb::shared::net::unequip_request request;
		request.guid = guid;
		m_connection.queue(request.serialize());
		m_context.audio.play(sound_bindings::event("item_place")); // ours only, as above
	}

	void in_game_screen::send_use_item(std::uint64_t guid)
	{
		if (m_player_dead || !m_networked)
		{
			return; // no using items while dead
		}
		// broken gate: a 0-durability item cannot be used until repaired (consumables are indestructible
		// today, so this future-proofs a wearable-with-use); the server enforces the same rule.
		if (const panel_item* item = find_owned_item_by_guid(guid);
		    item != nullptr && item->max_durability > 0 && item->current_durability == 0)
		{
			show_notice(hb::shared::net::notice_code::item_broken);
			return;
		}
		hb::shared::net::use_item_request request;
		request.guid = guid;
		m_connection.queue(request.serialize());
		// Consuming plays the character's gulp, for every consumable.
		if (const panel_item* item = find_owned_item_by_guid(guid);
		    item != nullptr && item->item_type == static_cast<int>(game::item_type::consumable))
		{
			play_sound_at(m_player, sound_bindings::character(sound_bindings::character_sound::consume,
			                                                  m_player.look().sex));
		}
	}

	void in_game_screen::send_pickup_request(std::uint32_t ground_instance_id)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::pickup_request request;
		request.ground_instance_id = ground_instance_id;
		m_connection.queue(request.serialize());
		// Optimistic, like the equip click: the client already gates range and ownership, so a refusal is
		// rare, and waiting for the server would put the sound noticeably behind the grab.
		m_context.audio.play(sound_bindings::event("item_obtained"));
	}

	bool in_game_screen::pointer_on_self(int logical_x, int logical_y)
	{
		// Over the player's sprite box or foot tile is a click on ourselves: a pickup, never a move.
		const world_point foot = entity_render_center(m_player, 0.0, tile_pixels);
		// re-fit into the world's aspect for the sprite-box test (no-op unless widescreen); tile_at_screen below
		// re-fits on its own, so it keeps the original UI coords.
		int wx = logical_x, wy = logical_y;
		m_context.target.map_ui_to_world(wx, wy, wx, wy);
		const int sx = static_cast<int>(std::lround(wx * m_camera_zoom));
		const int sy = static_cast<int>(std::lround(wy * m_camera_zoom));
		const int fx = m_camera.to_screen_x(foot.x);
		const int fy = m_camera.to_screen_y(foot.y);
		if (sx >= fx - self_pick_half_width && sx <= fx + self_pick_half_width &&
		    sy >= fy - self_pick_height_up && sy <= fy + self_pick_height_down)
		{
			return true;
		}
		const game::tile_coord tile = tile_at_screen(logical_x, logical_y);
		return tile.x == m_player.tile_x() && tile.y == m_player.tile_y();
	}

	self_pick in_game_screen::self_pick_at(int logical_x, int logical_y, const cursor_pick& hit)
	{
		// Pixel-perfect on ourselves, as pick_at tests remotes; the generous box is not used here.
		int wx = logical_x;
		int wy = logical_y;
		m_context.target.map_ui_to_world(wx, wy, wx, wy);
		const world_point foot = entity_render_center(m_player, 0.0, tile_pixels);
		const int rel_x = static_cast<int>(std::lround(wx * m_camera_zoom)) - m_camera.to_screen_x(foot.x);
		const int rel_y = static_cast<int>(std::lround(wy * m_camera_zoom)) - m_camera.to_screen_y(foot.y);
		self_pick result;
		result.on_sprite = m_hitmask.hit_test(m_player, true, rel_x, rel_y, creature_hit_margin_pixels);

		const remote_entity* other = hit.identifiable ? remote_of(hit.id) : nullptr;
		if (other == nullptr || other->sim == nullptr)
		{
			result.hides_pick = true; // nothing under the point contests us
			return result;
		}
		if (!result.on_sprite)
		{
			return result; // our art is not there at all: whatever was picked is what the player sees
		}
		// Both silhouettes cover the point: the one drawn later (row, then column) is on screen.
		const int self_depth = m_player.tile_y() * depth_tile_stride + m_player.tile_x();
		const int other_depth = other->sim->tile_y() * depth_tile_stride + other->sim->tile_x();
		result.hides_pick = self_depth > other_depth;
		return result;
	}

	bool in_game_screen::resolve_held_cursor(bool& on_self, bool& on_enemy, std::uint32_t& enemy_id)
	{
		// Shared prologue for the held handlers: classify the held cursor and drop a target it has left.
		if (m_player_dead)
		{
			return false;
		}
		// The frame's pick and self verdict, ordered as a click (self_pick_at).
		enemy_id = m_cursor_self.hides_pick ? 0 : m_cursor_pick.id;
		on_enemy = enemy_id != 0 && m_cursor_pick.attackable;
		on_self = m_cursor_self.hides_pick
		          && (m_cursor_self.on_sprite || pointer_on_self(m_context.mouse_x, m_context.mouse_y));
		if (m_attack_target_id != 0 && !(on_enemy && enemy_id == m_attack_target_id))
		{
			m_attack_target_id = 0; // cursor left the engaged target: stop attacking it (no sticky targeting)
			m_pending_attack_id = 0;
		}
		return true;
	}

	void in_game_screen::update_held_left_action()
	{
		// Re-select the held-left action from what is under the cursor now; the update blocks do the work.
		// Not while a swing, a cast or a hit reaction plays (HB-0354): the button is re-read once it ends. The
		// post-action hold does not pause it, since it gates movement only (the repath waits it out).
		if (const move_gate gate = movement_gate(); gate != move_gate::none && gate != move_gate::hold)
		{
			return;
		}
		bool on_self = false;
		bool on_enemy = false;
		std::uint32_t enemy_id = 0;
		if (!resolve_held_cursor(on_self, on_enemy, enemy_id))
		{
			return; // a dead player takes no held action
		}
		if (on_self)
		{
			// Not while a move is in flight: tile_x/y jump to the destination as a step starts.
			if (!m_pickup_held && !m_player.is_moving() && !m_has_move_goal)
			{
				m_mouse_held = false;
				m_pickup_held = true;
			}
			return;
		}
		if (on_enemy)
		{
			m_pickup_held = false;
			m_mouse_held = false;
			const remote_entity* enemy = remote_of(enemy_id);
			if (enemy != nullptr && enemy->sim != nullptr &&
			    m_attack_target_id != enemy_id) // engage a NEW target (abandons any prior chase inside engage_target)
			{
				engage_target(*enemy->sim, true);
			}
			return;
		}
		// over open ground -> walk toward the cursor. Coming FROM pickup / a just-cleared attack (or not yet moving),
		// start the move; the repath block then keeps walking to the cursor while held.
		if (m_pickup_held || !m_mouse_held)
		{
			m_pickup_held = false;
			m_mouse_held = true;
			m_repath_timer_seconds = repath_interval_seconds; // fire a repath immediately next tick
		}
	}

	void in_game_screen::update_held_right_action()
	{
		// The held right button follows the cursor but only acts: attack, pickup or face; it never moves.
		bool on_self = false;
		bool on_enemy = false;
		std::uint32_t enemy_id = 0;
		if (!resolve_held_cursor(on_self, on_enemy, enemy_id))
		{
			return; // a dead player takes no held action
		}
		if (on_self)
		{
			if (!m_pickup_held && !m_player.is_moving())
			{
				m_pickup_held = true;
			}
			return;
		}
		if (on_enemy)
		{
			m_pickup_held = false;
			const remote_entity* enemy = remote_of(enemy_id);
			if (enemy != nullptr && enemy->sim != nullptr && m_attack_target_id != enemy_id)
			{
				engage_target(*enemy->sim, false); // stationary: right click never paths or dashes
			}
			return;
		}
		// over open ground / no target: no attack, no pickup. The right-hold facing block turns us to the cursor.
		m_pickup_held = false;
	}

	void in_game_screen::begin_pickup()
	{
		// settle / not-busy gate (the on-tile rule: pickup starts only when fully on a tile and not mid-action);
		// a dead player cannot pick up until revive
		if (m_player_dead || m_pickup_cooldown_seconds > 0.0 || m_swing_busy_seconds > 0.0 ||
		    m_player_flinch_seconds > 0.0 || m_player.is_moving())
		{
			return;
		}
		// a pickup cancels any walk command / queued attack
		m_has_move_goal = false;
		m_path.clear();
		m_path_index = 0;
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		// play the pickup animation; the busy timer holds it through to its end (then update() settles to stand)
		m_player.start_action(game::entity_action::pickup);
		m_swing_busy_seconds =
			m_player.action_duration(static_cast<std::uint8_t>(game::entity_action::pickup));
		m_pickup_cooldown_seconds = pickup_cooldown_seconds;
		// grab a ground item under us if one is there (inert until the item system drops items)
		std::uint32_t top_id = 0;
		int top_z = -1;
		for (const auto& [instance_id, item] : m_ground_items)
		{
			if (item.tile_x == m_player.tile_x() && item.tile_y == m_player.tile_y() && item.z > top_z)
			{
				top_z = item.z;
				top_id = instance_id;
			}
		}
		if (top_z >= 0)
		{
			send_pickup_request(top_id); // the server re-resolves the authoritative top
		}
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

	void in_game_screen::show_notice(hb::shared::net::notice_code code)
	{
		std::string_view id;
		switch (code)
		{
		case hb::shared::net::notice_code::ground_tile_full: id = "world.notice.ground_tile_full"; break;
		case hb::shared::net::notice_code::inventory_full: id = "world.notice.inventory_full"; break;
		case hb::shared::net::notice_code::not_owner_yet: id = "world.notice.not_owner_yet"; break;
		case hb::shared::net::notice_code::too_far: id = "world.notice.too_far"; break;
		case hb::shared::net::notice_code::item_gone: id = "world.notice.item_gone"; break;
		case hb::shared::net::notice_code::on_cooldown: id = "world.notice.on_cooldown"; break;
		case hb::shared::net::notice_code::item_broken: id = "world.notice.item_broken"; break;
		case hb::shared::net::notice_code::cannot_afford: id = "world.notice.cannot_afford"; break;
		case hb::shared::net::notice_code::not_sellable: id = "world.notice.not_sellable"; break;
		// Spell cast refusals; spell_not_known is authored though only the acquisition path raises it.
		case hb::shared::net::notice_code::spell_not_known: id = "world.notice.spell_not_known"; break;
		case hb::shared::net::notice_code::not_enough_mana: id = "world.notice.not_enough_mana"; break;
		case hb::shared::net::notice_code::spell_on_cooldown: id = "world.notice.spell_on_cooldown"; break;
		case hb::shared::net::notice_code::out_of_range: id = "world.notice.out_of_range"; break;
		case hb::shared::net::notice_code::no_valid_target: id = "world.notice.no_valid_target"; break;
		case hb::shared::net::notice_code::cast_interrupted: id = "world.notice.cast_interrupted"; break;
		case hb::shared::net::notice_code::cast_failed: id = "world.notice.cast_failed"; break;
		case hb::shared::net::notice_code::magic_forbidden: id = "world.notice.magic_forbidden"; break;
		// The stat backstop split into three codes (2026-09-09, protocol.h 18 / 22 / 23); exactly one prints.
		case hb::shared::net::notice_code::int_too_low: id = "world.notice.int_too_low"; break;
		case hb::shared::net::notice_code::level_too_low: id = "world.notice.level_too_low"; break;
		case hb::shared::net::notice_code::spirit_too_low: id = "world.notice.spirit_too_low"; break;
		case hb::shared::net::notice_code::already_protected: id = "world.notice.already_protected"; break;
		// Safe attack mode refused the cast (notice_code 20); no-damage zones answer magic_forbidden instead.
		case hb::shared::net::notice_code::safe_mode_forbids: id = "world.notice.safe_mode_forbids"; break;
		// A status refused the action (notice_code 21), for all three gates, so the string names neither.
		case hb::shared::net::notice_code::status_forbids: id = "world.notice.status_forbids"; break;
		// Object use refusals (HB-0326); range, level and cooldown reuse too_far, level_too_low and on_cooldown.
		case hb::shared::net::notice_code::wrong_faction: id = "world.notice.wrong_faction"; break;
		case hb::shared::net::notice_code::item_required: id = "world.notice.item_required"; break;
		case hb::shared::net::notice_code::none:
		default: return; // nothing to show
		}
		show_local_notice(id);
	}

	void in_game_screen::show_local_notice(std::string_view lang_id)
	{
		m_notice_text = std::string(lang::get(lang_id));
		m_notice_seconds = ground_notice_seconds;
	}

	void in_game_screen::show_notice_text(std::string text, double seconds)
	{
		m_notice_text = std::move(text);
		m_notice_seconds = seconds;
	}

	void in_game_screen::handle_spell_scan_result(const hb::shared::net::spell_scan_result& result)
	{
		// The scan answer (spells.md 4.60): a snapshot drawn as a transient reading, composed here from values;
		// the name resolves through the content cache or shows raw.
		namespace loc = hb::shared::game::localization;
		const std::string display_name = m_context.content.localization().resolve(
			loc::ns_creature, result.target_name, loc::field_name, result.target_name);
		show_notice_text(std::vformat(lang::get("world.spell_scan_result"),
		                              std::make_format_args(display_name, result.hp, result.max_hp, result.mp,
		                                                    result.max_mp)),
		                 spell_scan_notice_seconds);
		hb::log::debug("scan: target {} ({}) hp {}/{} mp {}/{}", result.target_id, result.target_name, result.hp,
		               result.max_hp, result.mp, result.max_mp);
	}

	void in_game_screen::begin_attack(std::uint32_t target_id, std::uint8_t attack_type)
	{
		// face the target so the swing points at it (look it up in the streamed remotes)
		const auto found = m_remote_entities.find(target_id);
		if (found != m_remote_entities.end())
		{
			const game::entity& target = *found->second.sim;
			const game::direction face = game::direction_from_delta(target.tile_x() - m_player.tile_x(),
			                                                        target.tile_y() - m_player.tile_y());
			m_player.set_direction(static_cast<std::uint8_t>(face));
		}
		// Predict the swing: the stance picks the pose; a critical is a plain swing.
		const bool combat_swing = m_player.is_combat_stance();
		m_player.start_action(combat_swing ? game::entity_action::attack_combat
		                                   : game::entity_action::attack_peace);
		// busy for the swing duration; the next swing / settle-to-stand waits it out (a plain swing has no
		// extra hold - only the dash adds an impact hold, set in engage_target)
		m_swing_busy_seconds = m_player.action_duration(m_player.action());
		if (m_networked)
		{
			send_attack_request(target_id, attack_type,
			                    m_player.is_combat_stance() ? stance_combat : stance_peace);
		}
	}

	void in_game_screen::engage_target(const game::entity& target, bool allow_move)
	{
		if (m_player_dead)
		{
			return; // dead: cannot attack until revive
		}
		m_pending_interact_id = 0; // choosing a fight abandons any walk-to-talk intent
		set_pending_object_use(0, pending_use_attack); // ...and any walk-to-use intent
		const std::uint32_t target_id = target.id();
		const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(), target.tile_x(),
		                                           target.tile_y());

		// attack type from held modifiers. A dash is a movement, so it is only a left-click option (allow_move)
		// and only from exactly the dash distance; Alt = critical (the long-reach strike); else basic.
		std::uint8_t type = attack_type_basic;
		if (m_context.alt_down)
		{
			type = attack_type_critical;
		}
		else if (allow_move && m_context.shift_down && reach == dash_distance_tiles)
		{
			type = attack_type_dash;
		}

		const bool busy = m_swing_busy_seconds > 0.0; // mid-swing or in the recovery hold: cannot start a new one

		// Dash: predict the two-tile lunge and send the request; a one-shot, else fall back to a basic.
		if (type == attack_type_dash)
		{
			const int dx = (target.tile_x() > m_player.tile_x()) - (target.tile_x() < m_player.tile_x());
			const int dy = (target.tile_y() > m_player.tile_y()) - (target.tile_y() < m_player.tile_y());
			if (!m_player.is_moving() && !busy &&
			    tile_walkable(m_player.tile_x() + dx, m_player.tile_y() + dy) &&
			    !tile_entity_occupied(m_player.tile_x() + dx, m_player.tile_y() + dy))
			{
				m_has_move_goal = false;
				m_path.clear();
				m_path_index = 0;
				m_pending_attack_id = 0;
				m_attack_target_id = 0; // a dash does not auto-repeat (it would need a fresh 2-tile gap)
				// The lunge uses the stance's pose; a peace-stance dash deals no damage (server-enforced).
				m_player.start_lunge(game::direction_from_delta(dx, dy),
				                     static_cast<std::uint8_t>(m_player.is_combat_stance()
				                                                   ? game::entity_action::attack_combat
				                                                   : game::entity_action::attack_peace));
				// hold the down-strike frame so the lunge lands with impact (the original's attack-move beat)
				m_player.hold_action_frame(dash_strike_frame, dash_strike_hold_extra);
				m_swing_busy_seconds = m_player.action_duration(m_player.action()); // includes the impact hold
				if (m_networked)
				{
					send_attack_request(target_id, attack_type_dash,
					                    m_player.is_combat_stance() ? stance_combat : stance_peace);
				}
				return;
			}
			type = attack_type_basic; // could not dash right now: treat as a basic approach/strike
		}

		// BASIC / CRITICAL: strike now if within this type's reach (basic = 1 tile, critical = crit reach);
		// else engage + (left click only) walk/run in, queuing the swing to fire on arrival.
		const int max_reach = (type == attack_type_critical) ? m_crit_attack_range : hand_reach_tiles;
		const bool in_range = reach >= hand_reach_tiles && reach <= max_reach;
		m_attack_target_id = target_id; // engage for the hold-to-attack repeat (cleared on button-up)
		m_attack_target_type = type;
		if (in_range && !m_player.is_moving() && !busy)
		{
			m_has_move_goal = false; // a swing cancels any walk command
			m_path.clear();
			m_path_index = 0;
			m_pending_attack_id = 0;
			begin_attack(target_id, type);
		}
		else
		{
			m_pending_attack_id = target_id;
			m_pending_attack_type = type;
			if (reach > max_reach && allow_move)
			{
				m_mouse_held = false; // a chase-to-attack is a one-shot approach, not a held drag-repath
				m_repath_timer_seconds = 0.0;
				issue_move_to(target.tile_x(), target.tile_y());
			}
			// right click (no allow_move) out of reach: nothing moves; the pending self-cancels next update
		}
	}

	bool in_game_screen::npc_interactable(const remote_entity& remote) const
	{
		if (!remote.is_creature || remote.dead || remote.creature_id == 0)
		{
			return false;
		}
		// "interactable" reaches the client as authored dialogue content: a creature template with offerings
		// in the npc_dialogue cache is talkable (the server's creatures.interactable flag gates its side).
		if (m_context.content.offerings_of(remote.creature_id).empty())
		{
			return false;
		}
		// never talk to a hostile - the same shared relationship verdict the server enforces
		const game::relationship rel =
			game::compute_relationship(identity_of(m_player, true), identity_of(*remote.sim, false));
		return rel != game::relationship::enemy;
	}

	void in_game_screen::begin_npc_interact(const game::entity& target)
	{
		if (m_player_dead)
		{
			return; // dead: no chatting until revive
		}
		// Talking replaces combat intent; clear the held flags now, since the bar eats the mouse-up.
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		set_pending_object_use(0, pending_use_talk); // a walk to an object is abandoned too
		m_left_held = false;  // not a held action-follow (update_held_left_action)
		m_mouse_held = false; // not a held repath-to-cursor
		const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(), target.tile_x(),
		                                           target.tile_y());
		if (reach <= game::npc_interaction_range_tiles)
		{
			m_pending_interact_id = 0;
			send_npc_interact_request(target.id());
			return;
		}
		// out of range: walk toward the NPC and let update() fire the request on arrival (the click-to-
		// approach shape the queued attack uses)
		m_pending_interact_id = target.id();
		m_repath_timer_seconds = 0.0;
		issue_move_to(target.tile_x(), target.tile_y());
	}

	void in_game_screen::send_npc_interact_request(std::uint32_t npc_guid)
	{
		if (!m_networked)
		{
			return; // conversations are server-run; a local test has no server to answer
		}
		hb::shared::net::npc_interact_request request;
		request.npc_guid = npc_guid;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_npc_offering_request(std::uint32_t npc_guid, std::uint32_t offering_id)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::npc_offering_request request;
		request.npc_guid = npc_guid;
		request.offering_id = offering_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_npc_choice_request(std::uint32_t npc_guid, std::uint32_t choice_id)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::npc_choice_request request;
		request.npc_guid = npc_guid;
		request.choice_id = choice_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_npc_leave_request(std::uint32_t npc_guid)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::npc_leave_request request;
		request.npc_guid = npc_guid;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_chat_request(hb::shared::net::chat_channel channel, const std::string& text)
	{
		if (!m_networked)
		{
			return; // chat is server-routed; a local test has nobody to broadcast it
		}
		hb::shared::net::chat_send_request request;
		request.channel = channel;
		request.text = text;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_shop_open_request(std::uint32_t npc_guid, std::uint32_t offering_id)
	{
		if (!m_networked)
		{
			return; // shops are server-run; a local test has no server to answer
		}
		hb::shared::net::shop_open_request request;
		request.npc_guid = npc_guid;
		request.offering_id = offering_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_shop_buy_request(std::uint32_t item_id, int quantity)
	{
		if (!m_networked || m_shop_npc_guid == 0)
		{
			return;
		}
		hb::shared::net::shop_buy_request request;
		request.npc_guid = m_shop_npc_guid;
		request.item_id = item_id;
		const int max_quantity = std::max(1, static_cast<int>(m_shop_rates.max_buy_quantity)); // the server clamps alike
		request.quantity = static_cast<std::uint32_t>(std::clamp(quantity, 1, max_quantity));
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_shop_sell_request(std::uint64_t guid, int quantity)
	{
		if (!m_networked || m_shop_npc_guid == 0)
		{
			return;
		}
		hb::shared::net::shop_sell_request request;
		request.npc_guid = m_shop_npc_guid;
		request.guid = guid;
		request.quantity = static_cast<std::uint32_t>(std::max(0, quantity)); // 0 = the whole stack
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_shop_buyback_request(std::uint64_t buyback_id)
	{
		if (!m_networked || m_shop_npc_guid == 0)
		{
			return;
		}
		hb::shared::net::shop_buyback_request request;
		request.npc_guid = m_shop_npc_guid;
		request.buyback_id = buyback_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_shop_repair_request(std::uint64_t guid, bool repair_all)
	{
		if (!m_networked || m_shop_npc_guid == 0)
		{
			return;
		}
		hb::shared::net::shop_repair_request request;
		request.npc_guid = m_shop_npc_guid;
		request.guid = guid;
		request.repair_all = repair_all ? 1 : 0;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::reconcile_reject(int x, int y, std::uint8_t direction,
	                                      hb::shared::net::move_reject_reason reason)
	{
		// The server refused a predicted step: the tile is authoritative (a small correction glides), the pose
		// comes from start_rest(), and only an occupancy loss keeps the goal for a fresh path around the winner.
		using reject_reason = hb::shared::net::move_reject_reason;
		const bool occupancy_loss =
			reason == reject_reason::blocked_entity || reason == reject_reason::blocked_terrain;
		// HB-0354: a stagger or an action recovery expires on its own, so the walk is kept and resumes after it - a
		// bounded number of times, so a server that keeps refusing cannot loop the client
		const bool timed_reject = reason == reject_reason::staggered || reason == reject_reason::action_recovery;
		const bool timed_retry = timed_reject && m_has_move_goal && m_timed_reject_retries < max_timed_reject_retries;
		m_timed_reject_retries = timed_retry ? m_timed_reject_retries + 1 : 0;
#ifdef DEF_CLAUDE_TESTING
		const int rejected_from_x = m_player.tile_x();
		const int rejected_from_y = m_player.tile_y();
#endif
		// where the sprite is drawn RIGHT NOW, in fractional tiles - entity_render_center IS the expression the
		// draw places the sprite at, so this is exactly the pixel the correction starts from
		const world_point drawn = entity_render_center(m_player, 0.0, tile_pixels);
		const double drawn_tile_x = drawn.x / tile_pixels - 0.5;
		const double drawn_tile_y = drawn.y / tile_pixels - 0.5;
		const double correction_tiles =
			std::max(std::abs(drawn_tile_x - x), std::abs(drawn_tile_y - y));
		const bool glide = correction_tiles < move_correction_glide_max_tiles;

		m_player.set_direction(direction);
		m_player.start_rest(); // the stance-aware stand: a combat-stance player stays in combat stance
		if (glide)
		{
			// Glide the rubber-band; begin_slide still snaps past its own distance ceiling.
			m_player.glide_to(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
			                  move_correction_glide_seconds);
		}
		else
		{
			m_player.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
		}
		m_unconfirmed_moves = 0;
		m_path.clear();
		m_path_index = 0;
		if (occupancy_loss && m_has_move_goal)
		{
			// keep the goal and re-path from the authoritative tile (issue_move_to re-reads occupancy, so the
			// winner of the tile is routed around). issue_move_to re-sets m_has_move_goal itself.
			const game::tile_coord goal = m_move_goal;
			issue_move_to(goal.x, goal.y);
		}
		else if (timed_retry)
		{
			// wait the server's timer out from now, so the next step cannot beat it: a stagger whose hit was not seen
			// yet holds one hit animation, a recovery the server still runs holds a full post-action hold; the
			// movement gate keeps the re-planned path waiting until then
			if (reason == reject_reason::action_recovery)
			{
				m_move_hold_seconds = std::max(m_move_hold_seconds, game::post_action_move_hold_seconds);
			}
			else if (m_server_stagger_seconds <= 0.0)
			{
				note_local_stagger();
			}
			const game::tile_coord goal = m_move_goal;
			issue_move_to(goal.x, goal.y);
		}
		else
		{
			m_has_move_goal = false;
#ifdef DEF_CLAUDE_TESTING
			agent_walk_hint("blocked");
#endif
		}
		hb::log::info("move rejected by server (reason {}) - authoritative tile ({},{}){}",
		              static_cast<int>(reason), x, y, (occupancy_loss || timed_retry) ? ", re-pathing" : "");
#ifdef DEF_CLAUDE_TESTING
		// the same event type as a predicted step, flagged so an agent can tell a snap from a walk
		journal_record(journal_channel::state_player, "player_moved", [&](journal_fields& fields)
		{
			fields.add("from_x", rejected_from_x)
				.add("from_y", rejected_from_y)
				.add("to_x", x)
				.add("to_y", y)
				.add("direction", static_cast<int>(direction))
				.add("running", false)
				.add("predicted", false)
				.add("reason", "move_reject")
				.add("reject_reason", static_cast<int>(reason))
				.add("repathed", (occupancy_loss || timed_retry) && m_has_move_goal)
				.add("glided", glide);
		});
#endif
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
		constexpr color grid_color{255, 255, 255, 64};         // faint white lattice on tile seams
		constexpr color player_tile_color{255, 80, 80, 170};   // the exact tile the player stands on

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
		const int tile_left = origin_x + player_x * tile_pixels;
		const int tile_top = origin_y + player_y * tile_pixels;
		target.fill_rect(rect{tile_left, tile_top, tile_pixels, 1}, player_tile_color);
		target.fill_rect(rect{tile_left, tile_top + tile_pixels - 1, tile_pixels, 1}, player_tile_color);
		target.fill_rect(rect{tile_left, tile_top, 1, tile_pixels}, player_tile_color);
		target.fill_rect(rect{tile_left + tile_pixels - 1, tile_top, 1, tile_pixels}, player_tile_color);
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
		constexpr color marker_color{255, 80, 80, 255};
		constexpr int marker_half = 2;
		const int marker_x =
			static_cast<int>((origin_x + (static_cast<float>(m_player.tile_x()) + 0.5f) * tile_pixels) * scale);
		const int marker_y =
			static_cast<int>((origin_y + (static_cast<float>(m_player.tile_y()) + 0.5f) * tile_pixels) * scale);
		target.fill_rect(rect{marker_x - marker_half, marker_y - marker_half, marker_half * 2 + 1, marker_half * 2 + 1},
		                 marker_color);

		// The sun marker, clamped to the overview's edge when it sits outside the map.
		constexpr color sun_color{255, 216, 64, 255};
		constexpr color sun_core_color{255, 250, 210, 255};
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
		font& body = m_context.font_regular;
		const double draw_ms = m_smoothed_render_seconds * units::milliseconds_per_second;
		// FPS is now the user-facing counter (draw_fps_counter, Game settings) at (8,8); the debug overlay
		// keeps the dev-only diagnostics below it (draw cost, tiles, output/view).
		body.draw_text_shadowed(target, std::format("draw {:.2f} ms", draw_ms), readout_x, perf_readout_y,
		                        readout_text_color, readout_shadow_color);
		// Show the frame's load beside its cost: emitters from the controller, lit counted where the work happens.
		body.draw_text_shadowed(
			target,
			std::format("tiles {}  fx {}+{}  lit {}  emitters {}", m_last_tiles_drawn,
		                m_effects.world_sprite_count(), m_spells.world_sprite_count(), m_last_lit_effects,
		                m_lights.count()),
			readout_x, perf_readout_y + readout_line_height, readout_text_color, readout_shadow_color);
		// window output + the zoomed logical view + tile span, condensed onto one line below the counters
		int out_w = 0;
		int out_h = 0;
		target.get_output_size(out_w, out_h);
		const int view_w = m_camera.view_width();
		const int view_h = m_camera.view_height();
		const int tiles_w = (view_w + tile_pixels - 1) / tile_pixels;
		const int tiles_h = (view_h + tile_pixels - 1) / tile_pixels;
		body.draw_text_shadowed(target,
		                        std::format("{}x{} @{:.2f}x  view {}x{} ({}x{}t)", out_w, out_h, m_camera_zoom,
		                                    view_w, view_h, tiles_w, tiles_h),
		                        readout_x, perf_readout_y + readout_line_height * 2, readout_text_color,
		                        readout_shadow_color);
	}

	void in_game_screen::draw_light_overlay_world(renderer& target)
	{
		constexpr color bearing_color{255, 216, 64, 210};      // dotted ray: player toward the lamp
		constexpr color shadow_ray_color{110, 90, 255, 230};   // solid ray: the player's shadow direction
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
		constexpr color text_color{255, 220, 120, 255};
		constexpr color shadow_color{24, 16, 4, 255};
		constexpr double degrees_per_radian = 57.29577951308232;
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
		for (const auto& [object_id, object] : m_map_objects)
		{
			const game::object_sheet_cell cell = game::object_sheet_cell_of(object.display_id);
			const hb::shared::sprite_sheet::sprite_frame frame =
				m_context.object_sprites[cell.sprite].get_frame(cell.frame);
			const double art_left = object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x;
			const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
			const std::string text = std::to_string(object.display_id);
			const float x = to_ui_x(art_left + frame.width)
			    - static_cast<float>(label_font.measure_text(text) + object_id_label_padding);
			const float y =
				to_ui_y(art_top + frame.height) - static_cast<float>(line_height + object_id_label_padding);
			draw_plated_text(text, x, y);
		}

		// The middle-click target: outline its bounds and probe the cursor's art-local pixel inside them.
		if (m_debug_target_object == 0)
		{
			return;
		}
		const auto found = m_map_objects.find(m_debug_target_object);
		if (found == m_map_objects.end())
		{
			m_debug_target_object = 0; // the target streamed out of the interest area
			return;
		}
		const auto& object = found->second;
		const game::object_sheet_cell cell = game::object_sheet_cell_of(object.display_id);
		const hb::shared::sprite_sheet::sprite_frame frame =
			m_context.object_sprites[cell.sprite].get_frame(cell.frame);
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

	std::uint32_t in_game_screen::object_at(int ui_x, int ui_y, object_pick_filter filter) const
	{
		// the same UI -> world mapping the click-to-move picker uses
		m_context.target.map_ui_to_world(ui_x, ui_y, ui_x, ui_y);
		const double world_x = m_camera.to_world_x(static_cast<int>(std::lround(ui_x * m_camera_zoom)));
		const double world_y = m_camera.to_world_y(static_cast<int>(std::lround(ui_y * m_camera_zoom)));
		std::uint32_t best = 0;
		int best_tile_y = 0;
		int best_tile_x = 0;
		for (const auto& [object_id, object] : m_map_objects)
		{
			if (filter == object_pick_filter::interactive
			    && m_context.content.gameobject_interaction_of(object.gameobject_id) == nullptr)
			{
				continue;
			}
			// the art rect the object is drawn with: anchor tile + the frame's own pivot
			const game::object_sheet_cell cell = game::object_sheet_cell_of(object.display_id);
			const hb::shared::sprite_sheet::sprite_frame frame =
				m_context.object_sprites[cell.sprite].get_frame(cell.frame);
			const double art_left = object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x;
			const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
			if (world_x < art_left || world_x >= art_left + frame.width || world_y < art_top
			    || world_y >= art_top + frame.height)
			{
				continue;
			}
			// the topmost hit = the one drawn LAST (greater tile y, then greater tile x)
			if (best == 0 || object.tile_y > best_tile_y
			    || (object.tile_y == best_tile_y && object.tile_x > best_tile_x))
			{
				best = object_id;
				best_tile_y = object.tile_y;
				best_tile_x = object.tile_x;
			}
		}
		return best;
	}

	void in_game_screen::block_object_tiles([[maybe_unused]] std::uint32_t object_id, map_object& object)
	{
		const std::span<const game::footprint_offset> tiles =
			m_context.content.object_footprint_of(object.gameobject_id);
		object.footprint.assign(tiles.begin(), tiles.end());
		if (object.footprint.empty())
		{
			return; // the type blocks nothing, or the cache has not arrived (refresh_object_footprints catches up)
		}
		[[maybe_unused]] const game::footprint_change change =
			game::apply_object_footprint(m_map, object.tile_x, object.tile_y, object.footprint);
#ifdef DEF_CLAUDE_TESTING
		journal_object_footprint("object_footprint_set", object_id, object, change);
#endif
	}

	void in_game_screen::unblock_object_tiles([[maybe_unused]] std::uint32_t object_id, map_object& object)
	{
		if (object.footprint.empty())
		{
			return;
		}
		[[maybe_unused]] const game::footprint_change change =
			game::remove_object_footprint(m_map, object.tile_x, object.tile_y, object.footprint);
#ifdef DEF_CLAUDE_TESTING
		journal_object_footprint("object_footprint_cleared", object_id, object, change);
#endif
		object.footprint.clear();
	}

	void in_game_screen::clear_map_objects()
	{
		m_map_objects.clear();
		game::clear_object_footprints(m_map);
	}

	void in_game_screen::refresh_object_footprints()
	{
		m_footprint_cache_generation = m_context.content.generation();
		// the walk-behind columns derive from the same rows (HB-0341): re-derived on next sight
		m_object_depth_columns.clear();
		m_walk_behind_occluders.clear();
		game::clear_object_footprints(m_map);
		for (auto& [object_id, object] : m_map_objects)
		{
			object.footprint.clear(); // already lifted wholesale above
			block_object_tiles(object_id, object);
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void in_game_screen::journal_object_footprint(std::string_view type, std::uint32_t object_id,
	                                              const map_object& object, const game::footprint_change& change)
	{
		journal_record(journal_channel::state_map, type, [&](journal_fields& fields)
		{
			fields.add("object", object_id)
				.add("gameobject", object.gameobject_id)
				.add("x", object.tile_x)
				.add("y", object.tile_y)
				.add("tiles", object.footprint.size())
				.add("changed", change.changed)
				.add("off_map", change.off_map);
		});
	}
#endif

	const hb::shared::net::gameobject_interaction_cache_row* in_game_screen::object_interaction(
		std::uint32_t object_id) const
	{
		if (object_id == 0)
		{
			return nullptr;
		}
		const auto found = m_map_objects.find(object_id);
		if (found == m_map_objects.end())
		{
			return nullptr;
		}
		return m_context.content.gameobject_interaction_of(found->second.gameobject_id);
	}

	std::uint32_t in_game_screen::hovered_object_id() const
	{
		// the same precedence cursor_frame walks before it reaches an object
		const bool pointer_taken = m_warp_fade != warp_fade::none || !m_cast_spell_id.empty()
		                           || !m_cast_effect_id.empty() || is_charging_spell() || m_phase != phase::entered
		                           || m_player_dead;
		const bool entity_in_front = m_cursor_pick.identifiable && !m_cursor_self.hides_pick
		                             && remote_of(m_cursor_pick.id) != nullptr;
		if (pointer_taken || entity_in_front || object_interaction(m_cursor_object_id) == nullptr)
		{
			return 0;
		}
		return m_cursor_object_id;
	}

	int in_game_screen::object_cursor_frame(const hb::shared::net::gameobject_interaction_cache_row& row)
	{
		for (const object_cursor_rule& rule : object_cursor_rules)
		{
			if (static_cast<std::uint8_t>(rule.action) == row.action && rule.action_kind == row.action_kind)
			{
				return rule.frame;
			}
		}
		return cursor_frame_actionable; // interactive, but no cursor of its own yet
	}

	void in_game_screen::begin_object_use(std::uint32_t object_id)
	{
		if (m_player_dead)
		{
			return; // dead: no object use until revive
		}
		const auto found = m_map_objects.find(object_id);
		const hb::shared::net::gameobject_interaction_cache_row* row = object_interaction(object_id);
		if (found == m_map_objects.end() || row == nullptr)
		{
			return;
		}
		// Using an object replaces every other intent; the held flags go too, as the window may eat the mouse-up.
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		m_pending_interact_id = 0;
		m_left_held = false;
		m_mouse_held = false;
		const map_object& object = found->second;
		const int use_range = static_cast<int>(row->use_range);
		const int reach =
			game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(), object.tile_x, object.tile_y);
		game::tile_coord goal{};
		if (reach <= use_range || !nearest_use_tile(object, use_range, goal))
		{
			// in range now - or no tile in range to walk to, so the server's refusal says why
			set_pending_object_use(0, pending_use_used_in_range);
			m_path.clear();
			m_path_index = 0;
			m_has_move_goal = false;
			send_object_interact_request(object_id);
			return;
		}
		// out of range: walk in (user ruling), and update_pending_object_use sends the request on arrival
		set_pending_object_use(object_id, pending_use_walk_in);
		m_repath_timer_seconds = 0.0;
		issue_move_to(goal.x, goal.y);
	}

	bool in_game_screen::nearest_use_tile(const map_object& object, int use_range, game::tile_coord& tile) const
	{
		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		bool found = false;
		int best_reach = 0;
		int best_squared = 0;
		for (int dy = -use_range; dy <= use_range; ++dy)
		{
			for (int dx = -use_range; dx <= use_range; ++dx)
			{
				const int x = object.tile_x + dx;
				const int y = object.tile_y + dy;
				if (!tile_walkable(x, y))
				{
					continue;
				}
				// nearest by steps (Chebyshev), then by straight-line distance, so the walk ends facing the object
				const int reach = game::chebyshev_distance(player_x, player_y, x, y);
				const int squared = (x - player_x) * (x - player_x) + (y - player_y) * (y - player_y);
				if (!found || reach < best_reach || (reach == best_reach && squared < best_squared))
				{
					found = true;
					best_reach = reach;
					best_squared = squared;
					tile = game::tile_coord{x, y};
				}
			}
		}
		return found;
	}

	void in_game_screen::set_pending_object_use(std::uint32_t object_id, std::string_view reason)
	{
#ifdef DEF_CLAUDE_TESTING
		// a change only: the many intent resets clear a walk-to-use that usually was never set
		if (object_id != m_pending_object_use_id)
		{
			journal_object_use(object_id != 0 ? "object_use_pending" : "object_use_pending_cleared",
			                   object_id != 0 ? object_id : m_pending_object_use_id, reason);
		}
#else
		static_cast<void>(reason);
#endif
		m_pending_object_use_id = object_id;
	}

	void in_game_screen::update_pending_object_use()
	{
		if (m_pending_object_use_id == 0)
		{
			return;
		}
		const auto found = m_map_objects.find(m_pending_object_use_id);
		const hb::shared::net::gameobject_interaction_cache_row* row = object_interaction(m_pending_object_use_id);
		if (found == m_map_objects.end() || row == nullptr)
		{
			set_pending_object_use(0, pending_use_object_gone); // the object streamed out or stopped being usable
			return;
		}
		if (m_player.is_moving())
		{
			return;
		}
		const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(), found->second.tile_x,
		                                           found->second.tile_y);
		if (reach <= static_cast<int>(row->use_range))
		{
#ifdef DEF_CLAUDE_TESTING
			agent_walk_hint("in_range");
#endif
			m_path.clear();
			m_path_index = 0;
			m_has_move_goal = false;
			send_object_interact_request(m_pending_object_use_id);
			set_pending_object_use(0, pending_use_consumed);
		}
		else if (m_path_index >= m_path.size() && !m_has_move_goal)
		{
			set_pending_object_use(0, pending_use_out_of_reach); // walked as close as possible but still out of range: give up
		}
	}

	void in_game_screen::send_object_interact_request(std::uint32_t object_id)
	{
		if (!m_networked)
		{
			return; // object use is server-run; a local test has no server to answer
		}
		hb::shared::net::object_interact_request request;
		request.object_id = object_id;
		m_connection.queue(request.serialize());
#ifdef DEF_CLAUDE_TESTING
		m_object_request_in_flight = object_id;
		journal_object_use("object_use_requested", object_id, {});
#endif
	}

	void in_game_screen::send_object_dialog_close_request()
	{
		if (!m_networked || m_object_window_id == 0)
		{
			return;
		}
		hb::shared::net::object_dialog_close_request request;
		request.object_id = m_object_window_id;
		m_connection.queue(request.serialize());
#ifdef DEF_CLAUDE_TESTING
		journal_object_use("object_close_requested", m_object_window_id, {});
#endif
	}

	void in_game_screen::handle_object_dialog_open(const hb::shared::net::object_dialog_open& open)
	{
#ifdef DEF_CLAUDE_TESTING
		m_object_request_in_flight = 0;
		journal_object_use("object_dialog_opened", open.object_id, std::to_string(open.dialog_kind));
#endif
		if (open.dialog_kind != static_cast<std::uint8_t>(game::gameobject_dialog_kind::mailbox))
		{
			// a window this client cannot show: say so, and hand it straight back so the server closes it
			hb::log::warning("object window: object {} opened unknown dialog kind {}", open.object_id,
			                 open.dialog_kind);
			m_object_window_id = open.object_id;
			send_object_dialog_close_request();
			return;
		}
		// one object window at a time: the server already ended the previous one (superseded)
		m_object_window_id = open.object_id;
		m_dialogs.open(dialog_id::mailbox); // replaces an open instance in place, with a fresh Close
		hb::log::info("object window: mailbox opened at object {}", open.object_id);
	}

	void in_game_screen::handle_object_dialog_end(const hb::shared::net::object_dialog_end& end)
	{
		const bool ours = end.object_id == m_object_window_id && m_object_window_id != 0;
#ifdef DEF_CLAUDE_TESTING
		journal_object_use("object_dialog_ended", end.object_id,
		                   std::string(object_end_reason_name(end.reason)) + (ours ? "" : " ignored"));
#endif
		if (!ours)
		{
			return; // a window this client already dropped (it left our view or the map)
		}
		m_object_window_id = 0;
		m_dialogs.close(dialog_id::mailbox);
		hb::log::info("object window: object {} ended (reason {})", end.object_id, end.reason);
	}

	void in_game_screen::close_object_window_locally(std::string_view reason)
	{
		if (m_object_window_id == 0)
		{
			return;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_object_use("object_dialog_closed_locally", m_object_window_id, reason);
#endif
		hb::log::info("object window: object {} closed locally ({})", m_object_window_id, reason);
		m_object_window_id = 0;
		m_dialogs.close(dialog_id::mailbox);
	}

	std::unique_ptr<dialog> in_game_screen::make_mailbox_dialog()
	{
		return std::make_unique<mailbox_dialog>([this]() { send_object_dialog_close_request(); });
	}

#ifdef DEF_CLAUDE_TESTING
	std::string_view in_game_screen::object_end_reason_name(std::uint8_t reason)
	{
		using end_reason = hb::shared::net::object_dialog_end_reason;
		switch (static_cast<end_reason>(reason))
		{
		case end_reason::closed: return "closed";
		case end_reason::out_of_range: return "out_of_range";
		case end_reason::object_gone: return "object_gone";
		case end_reason::superseded: return "superseded";
		case end_reason::player_state: return "player_state";
		default: return "unknown";
		}
	}

	void in_game_screen::journal_object_use(std::string_view type, std::uint32_t object_id, std::string_view detail)
	{
		journal_record(journal_channel::state_player, type, [&](journal_fields& fields)
		{
			fields.add("object", object_id);
			if (const auto found = m_map_objects.find(object_id); found != m_map_objects.end())
			{
				fields.add("gameobject", found->second.gameobject_id)
					.add("x", found->second.tile_x)
					.add("y", found->second.tile_y);
			}
			if (!detail.empty())
			{
				fields.add("detail", detail);
			}
		});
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
		const fps_display mode = m_context.game.fps;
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
			append(std::format("fps {:.0f}", m_fps_current));
		}
		if (fps_shows_average(mode))
		{
			append(std::format("avg {:.0f}", m_fps_average));
		}
		if (fps_shows_one_percent(mode))
		{
			append(std::format("1% {:.0f}", m_fps_low));
		}
		if (!line.empty())
		{
			m_context.font_regular.draw_text_shadowed(target, line, fps_x, fps_y, readout_text_color,
			                                          readout_shadow_color);
		}
	}

	float in_game_screen::fitted_action_bar_scale() const
	{
		// the setting whose drawn bar is exactly the window wide: 150% at 640x480 would push the right-hand cells off
		const float fits_window = static_cast<float>(m_context.target.ui_width()) /
		                          (static_cast<float>(hud_width) * action_bar_scale_reference);
		return std::min(m_context.graphics.action_bar_scale, fits_window);
	}

	in_game_screen::hud_transform in_game_screen::hud_bg_transform() const
	{
		// The HUD background mapped to its on-screen rect, scaled about the bottom-centre; everything anchors inside
		// it.
		const float s = effective_action_bar_scale(fitted_action_bar_scale());
		const float cx = native_width / 2.0f;                                        // the bar is authored around the 640 centre...
		const float win_cx = static_cast<float>(m_context.target.ui_width()) / 2.0f; // ...and re-centred on the
		const float cy = static_cast<float>(native_height);                         // window's bottom-centre
		const float bg_left = win_cx + (static_cast<float>(hud_x) - cx) * s;
		const float bg_top = cy + (static_cast<float>(hud_y) - cy) * s;
		// Round the far edges too; the real scale is rounded size / authored size, so children match the grooves.
		const int bg_x0 = static_cast<int>(std::lround(bg_left));
		const int bg_y0 = static_cast<int>(std::lround(bg_top));
		const int bg_x1 = static_cast<int>(std::lround(bg_left + static_cast<float>(hud_width) * s));
		const int bg_y1 = static_cast<int>(std::lround(bg_top + static_cast<float>(hud_height) * s));
		hud_transform t;
		t.origin_x = bg_x0;
		t.origin_y = bg_y0;
		t.scale_x = static_cast<float>(bg_x1 - bg_x0) / static_cast<float>(hud_width);
		t.scale_y = static_cast<float>(bg_y1 - bg_y0) / static_cast<float>(hud_height);
		return t;
	}

	rect in_game_screen::hud_scale_rect(const hud_transform& t, const rect& r) const
	{
		// Map a HUD-local rect inside the background by its real scale, snapping each edge rather than the size.
		const float left = t.origin_x + (static_cast<float>(r.x) - static_cast<float>(hud_x)) * t.scale_x;
		const float top = t.origin_y + (static_cast<float>(r.y) - static_cast<float>(hud_y)) * t.scale_y;
		const int x0 = static_cast<int>(std::lround(left));
		const int y0 = static_cast<int>(std::lround(top));
		const int x1 = static_cast<int>(std::lround(left + static_cast<float>(r.width) * t.scale_x));
		const int y1 = static_cast<int>(std::lround(top + static_cast<float>(r.height) * t.scale_y));
		return rect{x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0)};
	}

	rect in_game_screen::hud_scale_rect(const rect& r) const
	{
		// one-off callers: recompute the frame-constant transform, then map through the overload
		return hud_scale_rect(hud_bg_transform(), r);
	}

	void in_game_screen::draw_hud_number(renderer& target, const hud_transform& t, const rect& anchor,
	                                     hud_number_align align, std::string_view text, font_face face,
	                                     float px, const color& tint, bool additive) const
	{
		// The face is requested AT `px`, so its metrics are already HUD-local and no other face's height is read.
		const float bar_scale = fitted_action_bar_scale();
		const float draw_scale = effective_action_bar_scale(bar_scale);
		// Nearest-sampled atlases are crisp only at their draw density: the bar scale (no UI scale here),
		// requested at the snapped bar scale while the draw stays exact.
		const float snapped_bar_scale =
			hud_number_atlas_scale_quantum * std::round(bar_scale / hud_number_atlas_scale_quantum);
		font& num_font = m_context.fonts.at(face, px, effective_action_bar_scale(snapped_bar_scale));
		const int text_w = num_font.measure_text(text);
		const int text_h = num_font.get_line_height();
		// place the text box inside the anchor per the alignment (each branch mirrors its call site's rounding)
		int local_x = anchor.x + (anchor.width - text_w) / 2;
		int local_y = anchor.y + (anchor.height - text_h) / 2;
		switch (align)
		{
		case hud_number_align::right:
			local_x = anchor.x + anchor.width - text_w; // hug the right end (vertical stays span-centred)
			break;
		case hud_number_align::badge_centred:
			local_x = anchor.x + anchor.width / 2 - text_w / 2; // centre on the mid-point (rounds independently)
			local_y = anchor.y + anchor.height / 2 - text_h / 2;
			break;
		case hud_number_align::centred:
		default:
			break; // the span-centre computed above
		}
		// the bar's bottom is the window's: a line box centred on the thin exp strip would hang its baseline past
		// it, so no number's line box may end below the HUD (HB-0304)
		local_y = std::min(local_y, hud_y + hud_height - text_h);
		const rect on = hud_scale_rect(t, rect{local_x, local_y, text_w, text_h});
		if (additive)
		{
			// a soft additive glow over the bar / medallion
			num_font.draw_text_scaled_additive(target, text, static_cast<float>(on.x), static_cast<float>(on.y),
			                                   draw_scale, tint);
			return;
		}
		// a flat label with a 1px drop shadow (only the map-name band takes this path)
		num_font.draw_text_scaled(target, text, static_cast<float>(on.x) + hud_number_shadow_offset,
		                          static_cast<float>(on.y) + hud_number_shadow_offset, draw_scale,
		                          hud_number_shadow_color);
		num_font.draw_text_scaled(target, text, static_cast<float>(on.x), static_cast<float>(on.y), draw_scale,
		                          tint);
	}

	void in_game_screen::hud_local_point(int screen_x, int screen_y, int& local_x, int& local_y) const
	{
		// inverse of hud_scale_rect: screen point back into unscaled HUD-local space for hit-testing.
		const hud_transform t = hud_bg_transform();
		local_x = static_cast<int>(
			std::lround(static_cast<float>(hud_x) + (static_cast<float>(screen_x) - t.origin_x) / t.scale_x));
		local_y = static_cast<int>(
			std::lround(static_cast<float>(hud_y) + (static_cast<float>(screen_y) - t.origin_y) / t.scale_y));
	}

	void in_game_screen::leave_to_menu()
	{
		close_connection_on_purpose();
		m_context.manager.set_screen<main_menu_screen>();
	}

	void in_game_screen::close_network()
	{
		close_connection_on_purpose();
	}

	void in_game_screen::handle_entry_event(const event& incoming)
	{
		// Escape does what the entering popup's button does, and only while that shows: the Cancel after the shared
		// waiting delay, or the way back once entry failed (which shows at once)
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			const entering_dialog* entering = m_dialogs.find_as<entering_dialog>(dialog_id::entering);
			if (m_phase == phase::failed || (entering != nullptr && entering->offers_leave()))
			{
				switch_character();
			}
			return;
		}
		// no world was entered: the failure notice's button is the only live control
		m_dialogs.handle_event(incoming, m_context);
	}

	void in_game_screen::switch_character()
	{
		// Drop the link and return to character select, still signed in.
		refresh_character_summary();
		close_connection_on_purpose();
		m_context.manager.set_screen<character_select_screen>();
	}

	void in_game_screen::refresh_character_summary()
	{
		// the map is set only by the spawn and a warp, so an empty one means the world never placed us: keep login's
		if (m_map_name.empty())
		{
			return;
		}
		for (hb::shared::net::character_summary& summary : m_context.session.characters)
		{
			if (summary.name != m_character)
			{
				continue;
			}
			summary.map_name = m_map_name;
			summary.level = static_cast<std::uint16_t>(m_vitals.level);
			if (m_inventory_received)
			{
				summary.worn.clear();
				for (const panel_item& piece : m_equipped_items)
				{
					summary.worn.push_back(hb::shared::net::worn_item{static_cast<std::uint16_t>(piece.display_id),
					                                                  static_cast<std::uint8_t>(piece.equip_position)});
				}
			}
			return;
		}
	}

	void in_game_screen::close_connection_on_purpose()
	{
		// The screen keeps polling through its fade-out; this marks the closed link as ours, not a drop.
		m_connection_closed_on_purpose = true;
		m_connection.close();
		// the ping belonged to the world link we just dropped; leaving it would report a stale value after a
		// logout or a character switch until the next world's first probe lands
		m_context.session.has_server_ping = false;
	}

	void in_game_screen::mark_local_player_dead()
	{
		if (m_player_dead)
		{
			return; // idempotent: the killing attack_event and an hp<=0 update can both report the same death
		}
		m_player_dead = true;
		// play the death animation (one-shot: it runs then holds its final frame) and drop every in-flight intent
		// so the body holds still - no queued path, no queued/held attack, no held pickup, no lingering flinch.
		m_player.start_action(game::entity_action::dying);
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
		m_mouse_held = false;
		m_right_held = false;
		m_pickup_held = false;
		m_pending_attack_id = 0;
		m_pending_interact_id = 0; // a dying click-to-talk intent dies with us
		set_pending_object_use(0, pending_use_dead); // ...and a walk-to-use one (the server ends an open object window itself)
		m_attack_target_id = 0;
		m_swing_busy_seconds = 0.0;
		m_player_flinch_seconds = 0.0;
		m_server_stagger_seconds = 0.0; // ...and no movement hold outlives the body (HB-0354)
		m_move_hold_seconds = 0.0;
		m_last_action_gate = move_gate::none;
		m_timed_reject_retries = 0;
		// Dying breaks the wind-up (IS-0011); dropped inline so the dying pose is not overwritten.
		m_server_cast_seconds = 0.0;
		m_cast_lock_seconds = 0.0;
		end_charge_output();
		m_say.clear_cast(m_player.id()); // the announcement is wind-up chrome and goes with it
		disarm_spell();
		// the "You have died" window: its Revive button is the way back (or leaving the world, which auto-revives
		// at the next login).
		m_dialogs.open(dialog_id::revive);
		hb::log::info("local player died - awaiting revive");
	}

	void in_game_screen::mark_local_player_revived()
	{
		if (!m_player_dead)
		{
			return; // idempotent: a re-broadcast status and the warp path can both report the same revive
		}
		m_player_dead = false;
		// Stand the body back up; start_rest() lets the stance decide the pose.
		m_player.start_rest();
		// Close the death window and any standing resurrection offer (the server clears it silently).
		m_dialogs.close(dialog_id::revive);
		m_dialogs.close(dialog_id::resurrect_offer);
		hb::log::info("local player revived in place - dead state cleared by the server's status");
	}

	//=============================================================================
	// Combat / world audio
	//=============================================================================

	void in_game_screen::play_sound_at(const game::entity& subject, std::string_view sound_id)
	{
		if (sound_id.empty())
		{
			return; // an unbound event is silent, not an error - seams may land before their bindings
		}
		const double world_x = subject.tile_x() * tile_pixels + tile_pixels / 2.0;
		const double world_y = subject.tile_y() * tile_pixels + tile_pixels / 2.0;
		// Tag the trigger with its entity, so each character gets its own voice cap.
		m_context.audio.play(sound_id, world_x, world_y, subject.id());
	}

	void in_game_screen::play_creature_sound(const remote_entity& remote, sound_bindings::creature_sound action)
	{
		if (!remote.is_creature || remote.sim == nullptr)
		{
			return;
		}
		// creature_id -> internal_name is the join: monster_sounds.json is keyed on the hb_world name, not
		// the template id, so a re-seeded database does not silently re-point every creature's voice.
		const hb::shared::net::creature_cache_row* row = m_context.content.creature_of(remote.creature_id);
		if (row == nullptr)
		{
			return;
		}
		play_sound_at(*remote.sim, sound_bindings::creature(row->internal_name, action));
	}

	sound_bindings::weapon_class in_game_screen::weapon_class_of(std::uint32_t object_id) const
	{
		// the worn list to read: our own equipped items, or the streamed overlay of a remote player
		const std::vector<panel_item>* worn = nullptr;
		if (object_id == m_player.id())
		{
			worn = &m_equipped_items;
		}
		else
		{
			const auto found = m_remote_entities.find(object_id);
			if (found == m_remote_entities.end())
			{
				return sound_bindings::weapon_class::none;
			}
			worn = &found->second.worn;
		}
		for (const panel_item& piece : *worn)
		{
			const bool is_weapon_slot =
				piece.equip_position == static_cast<int>(game::equip_position::right_hand) ||
				piece.equip_position == static_cast<int>(game::equip_position::two_hand);
			if (!is_weapon_slot)
			{
				continue;
			}
			// The model pak name is the interim weapon key for remotes (no sub_type on the wire).
			const item_catalog::item_display* display = item_catalog::get(piece.display_id);
			if (display != nullptr && !display->model.empty())
			{
				return sound_bindings::weapon_class_for_model(display->model);
			}
		}
		return sound_bindings::weapon_class::none; // unarmed: no swing, only the hand-attack impact
	}

	void in_game_screen::play_attack_sounds(const hb::shared::net::attack_event& event,
	                                        const game::entity* attacker, const game::entity* target,
	                                        const remote_entity* attacker_remote,
	                                        const remote_entity* target_remote)
	{
		// A creature attacking plays its voice, a player its weapon swing, whether or not it lands.
		if (attacker != nullptr)
		{
			if (attacker_remote != nullptr && attacker_remote->is_creature)
			{
				play_creature_sound(*attacker_remote, sound_bindings::creature_sound::attack);
			}
			else if (event.stance != stance_peace)
			{
				// Peace stance has no swing to hear; gated on the event's stance, not on `hit`.
				play_sound_at(*attacker, sound_bindings::weapon_swing(weapon_class_of(event.attacker_id)));
				// a critical adds the attacker's exertion voice OVER the swing (the original layered it
				// the same way) rather than replacing it
				if (event.attack_type == attack_type_critical)
				{
					play_sound_at(*attacker, sound_bindings::character(
						sound_bindings::character_sound::critical, attacker->look().sex));
				}
			}
		}
		if (event.hit != hb::shared::net::attack_hit_landed || target == nullptr)
		{
			return; // a miss or an evade has no impact and no pain
		}
		// Both sound, impact first then the victim's voice (1999 MapData.cpp); the impact reads the attacker's weapon.
		// Not yet matched: a creature's blow gives the hand thud where 1999 gave the blade impact.
		play_sound_at(*target, sound_bindings::weapon_hit(weapon_class_of(event.attacker_id)));
		if (target_remote != nullptr && target_remote->is_creature)
		{
			play_creature_sound(*target_remote, sound_bindings::creature_sound::damage);
		}
		else
		{
			play_sound_at(*target, sound_bindings::character(sound_bindings::character_sound::damage,
			                                                target->look().sex));
		}
	}

	void in_game_screen::restart_recoil_sounds(const game::entity& target, bool target_is_creature, bool with_sounds)
	{
		const std::uint32_t target_id = target.id();
		// A new recoil restarts the clock (1999 bSetOwner): one thud and one voice per recoil.
		const auto previous = std::find_if(m_pending_hit_sounds.begin(), m_pending_hit_sounds.end(),
		                                   [target_id](const pending_hit_sounds& sounds)
		                                   { return sounds.target_id == target_id; });
		const bool restarted = previous != m_pending_hit_sounds.end();
		if (restarted)
		{
			m_pending_hit_sounds.erase(previous);
		}
		if (!with_sounds && !restarted)
		{
			return; // a swing's recoil with nothing waiting: its own sounds played at its attack_event
		}
		double thud_seconds = 0.0;
		double voice_seconds = 0.0;
		if (with_sounds)
		{
			// Frames of the target's own hit action, over the duration this instance plays.
			const std::uint8_t hit_action = target_is_creature ? static_cast<std::uint8_t>(game::creature_action::hit)
			                                                   : static_cast<std::uint8_t>(game::entity_action::hit);
			const std::size_t nominal_frames =
				target_is_creature
					? game::creature_action_timings[static_cast<std::size_t>(game::creature_action::hit)].frames_per_direction
					: game::timing_of(game::entity_action::hit).frames_per_direction;
			const double frame_seconds = target.action_duration(hit_action) / static_cast<double>(nominal_frames);
			thud_seconds = recoil_thud_frame * frame_seconds;
			voice_seconds = recoil_voice_frame * frame_seconds;
			m_pending_hit_sounds.push_back(pending_hit_sounds{target_id, thud_seconds, voice_seconds, false});
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::audio_sound, "recoil_sounds", [&](journal_fields& fields)
		{
			fields.add("target", target_id)
				.add("scheduled", with_sounds)
				.add("restarted", restarted)
				.add("thud_ms", thud_seconds * units::milliseconds_per_second)
				.add("voice_ms", voice_seconds * units::milliseconds_per_second);
		});
#endif
	}

	void in_game_screen::update_recoil_sounds(double step_seconds)
	{
		for (auto it = m_pending_hit_sounds.begin(); it != m_pending_hit_sounds.end();)
		{
			it->thud_seconds -= step_seconds;
			it->voice_seconds -= step_seconds;
			// The target as it stands now: a kill plays the dying voice, a vanished body nothing.
			game::entity* target = nullptr;
			const remote_entity* remote = nullptr;
			bool target_dead = false;
			if (it->target_id == m_player.id())
			{
				target = &m_player;
				target_dead = m_player_dead;
			}
			else if (const auto found = m_remote_entities.find(it->target_id); found != m_remote_entities.end())
			{
				remote = &found->second;
				target = found->second.sim.get();
				target_dead = found->second.dead;
			}
			if (target == nullptr || target_dead)
			{
#ifdef DEF_CLAUDE_TESTING
				journal_record(journal_channel::audio_sound, "recoil_sounds_dropped", [&](journal_fields& fields)
				{
					fields.add("target", it->target_id).add("thud_played", it->thud_played);
				});
#endif
				it = m_pending_hit_sounds.erase(it);
				continue;
			}
			if (!it->thud_played && it->thud_seconds <= 0.0)
			{
				// the hand-attack impact: what 1999's sV2 = 0 resolved on a magic damage motion, and the binding an
				// unarmed blow's impact already uses
				play_sound_at(*target, sound_bindings::weapon_hit(sound_bindings::weapon_class::none));
				it->thud_played = true;
			}
			if (it->voice_seconds > 0.0)
			{
				++it;
				continue;
			}
			// the target's own voice, exactly as a blow's impact adds it: a creature's grunt, or a player's pain voice
			if (remote != nullptr && remote->is_creature)
			{
				play_creature_sound(*remote, sound_bindings::creature_sound::damage);
			}
			else
			{
				play_sound_at(*target, sound_bindings::character(sound_bindings::character_sound::damage,
				                                                target->look().sex));
			}
			it = m_pending_hit_sounds.erase(it);
		}
	}

	// Footfalls are never muted by a status, deliberately (spells.md 4.50 item 20): an invisible player is heard.
	void in_game_screen::update_footstep_sounds()
	{
		// Watch each entity for an animation STEP change (not the direction-major sheet frame).
		constexpr int footstep_step_a = 1;
		constexpr int footstep_step_b = 5;
		// `last` is the watched entity's OWN previous step - the local player's member, or the
		// remote_entity's field. It used to be a side map keyed by object id, which the entity outlived.
		const auto step = [&](const game::entity& subject, int& last, bool creature,
		                      const remote_entity* remote)
		{
			const int frame = static_cast<int>(subject.animation_step());
			const bool changed = frame != last;
			last = frame;
			if (!changed || !subject.is_moving())
			{
				return;
			}
			if (frame != footstep_step_a && frame != footstep_step_b)
			{
				return;
			}
			if (creature && remote != nullptr)
			{
				play_creature_sound(*remote, sound_bindings::creature_sound::move);
				return;
			}
			// a player's footfall: the run sound while running, else the walk
			const auto which = subject.is_running() ? sound_bindings::character_sound::run
			                                        : sound_bindings::character_sound::walk;
			play_sound_at(subject, sound_bindings::character(which, subject.look().sex));
		};
		step(m_player, m_player_last_animation_step, false, nullptr);
		for (auto& entry : m_remote_entities)
		{
			if (entry.second.sim != nullptr && !entry.second.dead)
			{
				step(*entry.second.sim, entry.second.last_animation_step, entry.second.is_creature,
				     &entry.second);
			}
		}
	}

	void in_game_screen::revive_character()
	{
		if (!m_player_dead)
		{
			return;
		}
		// ask the server to revive us at the home-town spawn. The authoritative warp home clears m_player_dead and
		// closes the window (apply_warp); nothing changes locally until it arrives.
		send_revive_request();
	}

	void in_game_screen::request_stance_change(bool combat)
	{
		if (m_player_dead)
		{
			return; // a corpse holds its pose until revive - the server refuses a dead player's request too
		}
		if (!m_networked)
		{
			// No authority to ask (no world server in a local session), so the pose is ours to set. This is
			// the ONLY path left that moves our own stance locally.
			m_player.set_combat_stance(combat);
			hb::log::info("stance {} (local)", combat ? "combat" : "peace");
#ifdef DEF_CLAUDE_TESTING
			journal_stance_changed();
#endif
			return;
		}
		if (m_phase != phase::entered)
		{
			return; // not in the world yet: nothing to ask, and the spawn seeds the pose anyway
		}
		// Ask, do not adopt: the server broadcasts entity_status_changed; a refusal is silent.
		hb::shared::net::stance_change_request request;
		request.combat_stance = combat ? stance_combat : stance_peace;
		m_connection.queue(request.serialize());
		hb::log::info("stance change requested: {}", combat ? "combat" : "peace");
#ifdef DEF_CLAUDE_TESTING
		journal_stance_requested(combat);
#endif
	}

	void in_game_screen::send_facing_change(std::uint8_t direction)
	{
		if (!m_networked || m_phase != phase::entered)
		{
			return; // no authority to tell (a local session), or not in the world yet
		}
		// A turn that is not part of a step reaches the wire here; the caller only sends an actual change.
		hb::shared::net::facing_change_request request;
		request.direction = direction;
		m_connection.queue(request.serialize());
		hb::log::debug("facing change requested: {}", static_cast<int>(direction));
#ifdef DEF_CLAUDE_TESTING
		journal_facing_requested(direction);
#endif
	}

	void in_game_screen::send_revive_request()
	{
		if (!m_networked)
		{
			return; // revive is a server action; a local test has no server to warp us home
		}
		hb::shared::net::revive_request request;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_resurrect_answer(bool accept)
	{
		if (!m_networked)
		{
			return; // the raise is a server action; a local test has nobody to answer
		}
		// The answer names no offer: the server holds one per dead player and drops an answer to none.
		hb::shared::net::resurrect_answer answer;
		answer.accept = accept ? 1 : 0;
		m_connection.queue(answer.serialize());
	}

	void in_game_screen::handle_resurrect_offer(const hb::shared::net::resurrect_offer& offer)
	{
		// A second offer replaces the first, as on the server; one path for first and replacement.
		m_dialogs.open(dialog_id::resurrect_offer);
		if (auto* prompt = m_dialogs.find_as<resurrect_offer_dialog>(dialog_id::resurrect_offer))
		{
			prompt->set_offer(offer.caster_name, offer.caster_id, offer.expires_ms, m_context);
		}
		hb::log::info("resurrection offered by {} ({}), {} ms to answer", offer.caster_name, offer.caster_id,
		              offer.expires_ms);
	}

	void in_game_screen::send_allocate_stats(const std::array<int, hb::shared::net::character_stat_count>& deltas)
	{
		if (!m_networked)
		{
			return; // stat allocation is server-authoritative; a local test has no server to validate + persist it
		}
		hb::shared::net::allocate_stats_request request;
		for (std::size_t i = 0; i < request.deltas.size(); ++i)
		{
			request.deltas[i] = static_cast<std::int16_t>(deltas[i]);
		}
		m_connection.queue(request.serialize());
	}

	bool in_game_screen::handle_hud_press(const event& incoming)
	{
		// A press on the HUD bar is consumed; the stance button toggles, a grid cell opens its window.
		if (incoming.type != event_type::mouse_button_down
		    || (incoming.button != mouse_button::left && incoming.button != mouse_button::right))
		{
			return false;
		}
		// map the cursor into the HUD's UNSCALED space (the bar scales about its bottom-centre) before
		// hit-testing, so clicks land on the bar wherever the user sized it.
		int hud_px = 0;
		int hud_py = 0;
		hud_local_point(incoming.x, incoming.y, hud_px, hud_py);
		if (!hud_bar_rect().contains(hud_px, hud_py))
		{
			return false;
		}
		if (incoming.button == mouse_button::left)
		{
			if (hud_stance_rect().contains(hud_px, hud_py))
			{
				if (!m_player_dead) // a dead player cannot change stance until revive
				{
					// the click sound is BUTTON feedback (the press did happen); the pose itself
					// waits on the server's entity_status_changed, as the Tab path does.
					m_context.audio.play_ui_click();
					request_stance_change(!m_player.is_combat_stance());
				}
			}
			else
			{
				const int cell = hud_action_cell_at(hud_px, hud_py);
				if (cell >= 0)
				{
					m_context.audio.play_ui_click(); // every action-grid cell click clicks
					// every cell shows its pressed art while the button is held; the action itself stays on the press
					m_hud_pressed_action = cell;
				}
				if (cell == hud_settings_cell)
				{
					// the bottom-right action button is the ONLY way to open Settings (user rule)
					if (!m_dialogs.is_open(dialog_id::settings))
					{
						m_dialogs.open(dialog_id::settings);
					}
				}
				else if (cell == hud_inventory_cell)
				{
					// the (0,1) action button shows/hides the inventory window (now a dialog)
					m_dialogs.toggle(dialog_id::inventory);
				}
				else if (cell == hud_character_cell)
				{
					// the (0,0) action button toggles the Character window (equipment + stats)
					m_dialogs.toggle(dialog_id::character_sheet);
				}
				else if (cell == hud_spellbook_cell)
				{
					// the (0,2) action button opens the spell-book: the effect-preview list (.claude/design/effects.md)
					m_dialogs.toggle(dialog_id::spell_book);
				}
			}
		}
		return true;
	}

	void in_game_screen::release_held_button(const event& incoming)
	{
		if (incoming.type != event_type::mouse_button_up)
		{
			return;
		}
		if (incoming.button == mouse_button::left)
		{
			// the action-grid press ends with the left button too: a cell that opened a window under the cursor
			// would otherwise never see the release and stay drawn pressed (HB-0305)
			m_hud_pressed_action = -1;
			m_left_held = false;
			m_mouse_held = false;
			m_pickup_held = false; // releasing ends a hold-to-pickup
			// releasing the button ends a hold-to-attack sequence. A swing already queued (m_pending_attack_id)
			// still fires once, so even a quick click lands exactly one swing.
			m_attack_target_id = 0;
		}
		else if (incoming.button == mouse_button::right)
		{
			m_right_held = false;
			m_pickup_held = false;  // releasing ends a hold-to-pickup
			m_attack_target_id = 0; // ending a right-hold stationary attack disengages too
		}
	}

	void in_game_screen::handle_event(const event& incoming)
	{
		// A release clears its button's held state FIRST, whoever consumes it below: a world press whose release a
		// window ate (the big map, HB-0362) used to leave the button held and the player walking after the cursor.
		release_held_button(incoming);
		if (m_phase == phase::disconnected)
		{
			// The connection-lost notice is modal and owns every event: OK, Enter and Escape leave to the menu.
			m_dialogs.handle_event(incoming, m_context);
			return;
		}
		if (m_phase == phase::failed ||
		    (m_phase == phase::connecting && incoming.type == event_type::key_down && incoming.key == key_code::escape))
		{
			handle_entry_event(incoming);
			return;
		}
		// a mouse click during an Alt hold marks it as Alt+click (not a clean tap), so the ground-label toggle
		// (toggle mode) is suppressed for that Alt - the same Alt is also the critical-attack modifier.
		if (incoming.type == event_type::mouse_button_down && m_context.alt_down)
		{
			m_alt_click_since_press = true;
		}
		// Hit-test order follows draw order: the bar's press outranks normal windows, but not a modal,
		// a capturing window or a live item drag (measured 2026-09-06: a window over the bar ate its clicks),
		// nor a window drawn over the bar because it is too tall to fit above it (HB-0286).
		if (m_phase == phase::entered && !m_dialogs.has_modal() && !m_dialogs.any_capturing()
		    && !m_dialogs.broker().active() && !m_dialogs.covers_bar_at_cursor(m_context)
		    && handle_hud_press(incoming))
		{
			return;
		}
		// Every window is a dialog in the manager; a modal blocks everything, non-modal windows leave Esc alone.
		if (m_dialogs.handle_event(incoming, m_context))
		{
			return;
		}
		// Chat next, before every world hotkey: an open input line owns the keyboard (spells.md 4.50 item 6).
		if (m_phase == phase::entered && m_chat.handle_event(incoming))
		{
			return;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape && m_npc_bar.active())
		{
			// an open NPC conversation owns Escape: leave it (nothing else is waiting to claim Escape once
			// the bar is closed - it cancels and does nothing else, see the note below)
			send_npc_leave_request(m_npc_bar.npc_guid());
			m_npc_bar.close();
			return;
		}
		// Escape cancels and does nothing else (spells.md 4.50 item 6); its consumers all returned above.
		// Ctrl+R latches running (the original's toggle), taking effect at the next step.
		if (incoming.type == event_type::key_down && incoming.key == key_code::r && incoming.ctrl)
		{
			m_context.game.run_toggle = !m_context.game.run_toggle;
			hb::log::info("run toggle {}", m_context.game.run_toggle ? "on" : "off");
			return;
		}
		// Ctrl+A latches safe attack mode (the original's chord, Game.cpp:25003-25011); it starts off (user,
		// 2026-09-08).
		if (incoming.type == event_type::key_down && incoming.key == key_code::a && incoming.ctrl)
		{
			m_context.game.safe_attack = !m_context.game.safe_attack;
			// Persisted at the toggle, since client.json is only written when a setting is applied (user report,
			// 2026-09-08).
			if (m_context.persist_game_settings)
			{
				m_context.persist_game_settings();
			}
			// A client-local notice: the toggle is the client's own.
			show_local_notice(m_context.game.safe_attack ? "world.local_notice.safe_attack_on"
			                                             : "world.local_notice.safe_attack_off");
			hb::log::info("safe attack mode {}", m_context.game.safe_attack ? "on" : "off");
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::state_player, "safe_attack_changed",
			               [this](journal_fields& fields)
			               { fields.add("safe_attack", m_context.game.safe_attack); });
#endif
			return;
		}
		// M (no Ctrl) toggles the near-full-screen big map (Ctrl+M, below, is the corner-minimap show/hide).
		if (incoming.type == event_type::key_down && incoming.key == key_code::m && !incoming.ctrl)
		{
			m_dialogs.toggle(dialog_id::big_map);
			return;
		}
		// Ctrl+M shows/hides the corner minimap (a persisted Game setting; update() reconciles the actual window).
		if (incoming.type == event_type::key_down && incoming.key == key_code::m && incoming.ctrl)
		{
			m_context.game.show_minimap = !m_context.game.show_minimap;
			if (m_context.persist_game_settings)
			{
				m_context.persist_game_settings();
			}
			hb::log::info("minimap {}", m_context.game.show_minimap ? "shown" : "hidden");
			return;
		}
		// Tab asks the server for the other stance and renders its broadcast; nothing is latched locally.
		if (incoming.type == event_type::key_down && incoming.key == key_code::tab && !m_player_dead)
		{
			request_stance_change(!m_player.is_combat_stance());
			return;
		}
#ifdef DEF_CLAUDE_TESTING
		// 'z' steps the dev camera zoom out a quarter, wrapping; not a user setting and never persisted.
		if (incoming.type == event_type::key_down && incoming.key == key_code::z)
		{
			float next = m_context.game.debug_camera_zoom + camera_zoom_step;
			if (next > max_camera_zoom + camera_zoom_step / 2.0f)
			{
				next = min_camera_zoom; // past 4x-area: wrap around to the close-up view
			}
			m_context.game.debug_camera_zoom = next; // applied by update()'s dev view-state sync
			hb::log::info("camera zoom {:.2f}x (dev, not persisted)", next);
			return;
		}
#endif
		// 'o' cycles the persisted shadow style; casters rebuild lazily on their next draw.
		if (incoming.type == event_type::key_down && incoming.key == key_code::o)
		{
			const shadow_mode next = next_shadow_mode(m_context.graphics.shadow);
			m_context.graphics.shadow = next;
			m_context.persist_graphics_settings();
			m_shadow_label_seconds = shadow_label_seconds;
			hb::log::info("{}", shadow_mode_label(next));
			return;
		}
		// The damage-number face is a Settings row now; do not reintroduce a hidden key for a persisted setting.
#ifdef DEF_CLAUDE_TESTING
		// the dev view toggles flip the live game_settings (the Settings Debug tab drives the same fields); the
		// effects with side effects - free-cam attach/detach, camera/minimap zoom - are applied in update()'s sync.
		if (incoming.type == event_type::key_down && incoming.key == key_code::g)
		{
			m_context.game.debug_grid = !m_context.game.debug_grid;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::v)
		{
			m_context.game.debug_overview = !m_context.game.debug_overview;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::p)
		{
			m_context.game.debug_path = !m_context.game.debug_path;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::h)
		{
			m_context.game.debug_tints = !m_context.game.debug_tints; // teleport/object/non-walkable tile tints
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::c)
		{
			m_context.game.debug_free_cam = !m_context.game.debug_free_cam; // detach/attach applied in update()'s sync
		}
		if (m_free_cam && incoming.type == event_type::key_down)
		{
			switch (incoming.key)
			{
			case key_code::left: m_camera.pan_free(-free_cam_pan_pixels, 0.0); break;
			case key_code::right: m_camera.pan_free(free_cam_pan_pixels, 0.0); break;
			case key_code::up: m_camera.pan_free(0.0, -free_cam_pan_pixels); break;
			case key_code::down: m_camera.pan_free(0.0, free_cam_pan_pixels); break;
			default: break;
			}
		}
#endif
		// (the wheel-over-minimap zoom now lives in minimap_dialog, which consumes it before this point.)
		// the + / - keys zoom the minimap too (no cursor position needed); ignored when this map has no minimap
		if (incoming.type == event_type::key_down && incoming.key == key_code::plus && !m_minimap.is_empty())
		{
			m_minimap.cycle_zoom(1);
			m_context.game.debug_minimap_zoom = static_cast<int>(m_minimap.zoom());
			return;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::minus && !m_minimap.is_empty())
		{
			m_minimap.cycle_zoom(-1);
			m_context.game.debug_minimap_zoom = static_cast<int>(m_minimap.zoom());
			return;
		}

		if (m_phase != phase::entered)
		{
			return;
		}

		// (the HUD action bar's own press is offered BEFORE the dialog stack, at the top of this function -
		// it draws above every normal-tier window, so it must be hit-tested above them too.)

		// an open NPC conversation: the bar hit-tests its own buttons and CONSUMES every other world click
		// (the world stays visible but not clickable), while the HUD - handled above - keeps working.
		if (m_npc_bar.active() && m_npc_bar.handle_event(incoming))
		{
			return;
		}

		// an open shop window locks the player in place until it is closed (like the conversation bar): swallow
		// world move/attack/face clicks, while the shop window + HUD - handled above - keep working.
		if (m_shop_npc_guid != 0)
		{
			return;
		}

		// a window that blocks world input swallows world move/attack/face clicks while it is up (the action bar
		// above still works). None does today: the big map leaves the world clickable beside it (HB-0362).
		if (m_dialogs.blocks_world_input())
		{
			return;
		}
		// dead: a killed player is immovable and cannot act - swallow every world command until they revive (the
		// action bar / windows above still work, so the revive + Settings buttons stay reachable).
		if (m_player_dead)
		{
			return;
		}

		// Left click paths to a destination; holding re-paths toward the cursor. Minimap clicks never reach here.
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			// A spell-book cast consumes the click (user directive: no move while casting); this is the aim click,
			// never gated on the wind-up. The button still counts as held: kept down through the cast, it moves the
			// player once the post-action hold has passed (HB-0354).
			if (!m_cast_spell_id.empty())
			{
				m_left_held = true;
				if (m_cast_arm == spell_arm_state::released)
				{
#ifdef DEF_CLAUDE_TESTING
					// Journal the swallowed click: its silence made a bridge cast read as "clicking does not fire".
					journal_cast_click_ignored(incoming.x, incoming.y, cast_ignored_aim_sent);
#endif
					return; // aimed already: waiting for the resolve or a refusal (click swallowed)
				}
				cast_armed_spell(incoming.x, incoming.y);
				return;
			}
			if (is_charging_spell())
			{
				m_left_held = true;
#ifdef DEF_CLAUDE_TESTING
				// Winding up with nothing armed: the server still roots the caster, so the click cannot be a move.
				journal_cast_click_ignored(incoming.x, incoming.y, cast_ignored_charging);
#endif
				return;
			}
			if (!m_cast_effect_id.empty())
			{
				const game::tile_coord tile = tile_at_screen(incoming.x, incoming.y);
				const double world_x = tile.x * tile_pixels + tile_pixels / 2.0;
				const double world_y = tile.y * tile_pixels + tile_pixels / 2.0;
				m_effects.spawn(m_cast_effect_id, world_x, world_y, m_cast_blend_override, m_context.target,
				                m_context.archives);
				return;
			}
			m_left_held = true; // arm the held-action follow (update_held_left_action re-selects the mode by cursor)
			// What you click is what you see: the pick first, and self-pickup only where our sprite is on top.
			const cursor_pick hit = pick_at(incoming.x, incoming.y);
			const self_pick self = self_pick_at(incoming.x, incoming.y, hit);
			// An attackable entity is targeted (Alt critical, Shift dash, else basic); otherwise talk, pickup or walk.
			if (!self.hides_pick)
			{
				const remote_entity* target = remote_of(hit.id);
				if (target != nullptr && target->sim != nullptr)
				{
					if (hit.attackable)
					{
						engage_target(*target->sim, true); // left click: movement (path + dash) allowed
						return;                            // consume the click: do not also issue a generic move
					}
					// a non-attackable INTERACTABLE NPC routes the click to TALK: approach + open the
					// conversation (.claude/design/decisions/npc-dialogue.md). Never falls through to a move.
					if (hit.interactable)
					{
						begin_npc_interact(*target->sim);
						return;
					}
				}
			}
			// a click-to-use object (the mailbox): use it, walking in first when out of range. Our own drawn body
			// in front of it keeps the click, as the hover cursor does.
			if (!self.on_sprite)
			{
				if (const std::uint32_t object_id = object_at(incoming.x, incoming.y, object_pick_filter::interactive);
				    object_id != 0)
				{
					begin_object_use(object_id);
					return;
				}
			}
			// clicking your OWN character (silhouette, sprite box or foot tile) initiates a pickup, never a move.
			if (self.on_sprite || pointer_on_self(incoming.x, incoming.y))
			{
				m_pickup_held = true; // hold to keep picking up (drains the tile's stack top-down)
				begin_pickup();
				return;
			}
			m_pending_attack_id = 0;   // a plain ground click clears any queued attack
			m_attack_target_id = 0;    // ...and disengages the hold-to-attack target
			m_pending_interact_id = 0; // ...and abandons a walk-to-talk intent (the player changed their mind)
			set_pending_object_use(0, pending_use_ground_click); // ...and a walk-to-use intent
			// A PLAIN GROUND CLICK IS PLAYER INTENT, so it is one of the two places Illusion Movement's
			// mirror applies (illusion_mirror_goal; a no-op when no inverting status is live).
			const game::tile_coord target = illusion_mirror_goal(tile_at_screen(incoming.x, incoming.y));
			m_mouse_held = true;
			// HB-0354: a move click during a swing, a cast, a hit reaction or the post-action hold is ignored; the
			// button still counts as held, so the repath walks to the cursor once the gate clears
			if (const move_gate gate = movement_gate(); gate != move_gate::none)
			{
				m_repath_timer_seconds = repath_interval_seconds;
#ifdef DEF_CLAUDE_TESTING
				journal_move_gated(gate, "click");
#endif
				return;
			}
			m_repath_timer_seconds = 0.0;
			issue_move_to(target.x, target.y);
		}
		// (a release's held flags were cleared at the top of handle_event, before any window could take it)
		// Right button: a stationary attack on a creature; on ground, stop while moving or face the cursor.
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::right)
		{
			m_right_held = true;
			m_facing_timer_seconds = 0.0;
			// A cast in flight owns the right button and cancels it until spell_cast_resolved (spells.md 4.35 point 4).
			if (has_cancellable_cast())
			{
				cancel_armed_cast();
				return;
			}
			// Same ordering as the left click (self_pick_at).
			const cursor_pick right_hit = pick_at(incoming.x, incoming.y);
			const self_pick right_self = self_pick_at(incoming.x, incoming.y, right_hit);
			const remote_entity* right_target =
				(!right_self.hides_pick && right_hit.attackable) ? remote_of(right_hit.id) : nullptr;
			if (right_target != nullptr && right_target->sim != nullptr)
			{
				engage_target(*right_target->sim, false); // right click: stationary - no path, no dash
				return;
			}
			// a right click on your own character also initiates a pickup (consumed, never a facing/move)
			if (right_self.on_sprite || pointer_on_self(incoming.x, incoming.y))
			{
				m_pickup_held = true; // hold to keep picking up (drains the tile's stack top-down)
				begin_pickup();
				return;
			}
			if (!m_player.is_moving())
			{
				face_cursor(incoming.x, incoming.y);
			}
		}
#ifdef DEF_CLAUDE_TESTING
		// Middle click with the object-ids overlay: target the object under the cursor for art-local probing.
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::middle
		    && m_context.game.debug_object_ids)
		{
			m_debug_target_object = object_at(incoming.x, incoming.y, object_pick_filter::any);
		}
#endif
	}

	void in_game_screen::advance_world_clock(double step_seconds)
	{
		// Advance the sky phase by phase, since day and night run at their own rates; the night segment
		// 0.75 -> 1.0 -> 0.25 is walked unwrapped as 0.75 -> 1.25, as the server walks it.
		double remaining = step_seconds;
		int walk = clock_phase_walk_limit;
		while (remaining > 0.0 && walk-- > 0)
		{
			const bool in_day = game::is_day_phase(m_sky_time01);
			const double phase_seconds = in_day ? m_sky_day_seconds : m_sky_night_seconds;
			if (phase_seconds <= 0.0)
			{
				// No pace for this phase: hold rather than invent a rate; the next push corrects it.
				break;
			}
			const double rate = (in_day ? game::day_phase_span : game::night_phase_span) / phase_seconds;
			// Where this phase ends, unwrapped; each boundary belongs to the phase it opens.
			const double phase_end = in_day ? game::day_phase_end
			                                : (m_sky_time01 >= game::day_phase_end
			                                       ? clock_full_cycle + game::day_phase_start
			                                       : game::day_phase_start);
			const double distance = phase_end - m_sky_time01;
			const double step = remaining * rate;
			if (step < distance)
			{
				m_sky_time01 += step;
				remaining = 0.0;
			}
			else
			{
				// land exactly on the boundary and carry the leftover REAL time into the next phase, where
				// it is spent at that phase's own rate
				m_sky_time01 = phase_end;
				remaining -= distance / rate;
			}
			m_sky_time01 = clock_wrapped(m_sky_time01);
		}
		// The correction owed to the last push, handed over linearly across its window.
		if (m_sky_correction_seconds > 0.0)
		{
			const double slice = std::min(step_seconds, m_sky_correction_seconds);
			const double applied = m_sky_time_correction * (slice / m_sky_correction_seconds);
			m_sky_time_correction -= applied;
			m_sky_correction_seconds -= slice;
			m_sky_time01 = clock_wrapped(m_sky_time01 + applied);
			if (m_sky_correction_seconds <= 0.0)
			{
				m_sky_time_correction = 0.0;
				m_sky_correction_seconds = 0.0;
			}
		}
	}

	void in_game_screen::apply_world_clock(std::uint16_t time_scaled, std::uint16_t day_seconds,
	                                       std::uint16_t night_seconds)
	{
#ifdef DEF_CLAUDE_TESTING
		if (m_agent_sky_time_override)
		{
			return; // a frozen testing sky ignores the server's clock until set_time_of_day "off"
		}
#endif
		const double authoritative = time_scaled / game::clock_time_scale_max;
		// a pace we have never been told is a clock that has never run locally, so there is no drift to
		// ease - the first push simply says what time it is
		const bool had_pace = m_sky_day_seconds > 0.0 || m_sky_night_seconds > 0.0;
		m_sky_day_seconds = day_seconds;
		m_sky_night_seconds = night_seconds;
		// the disagreement, measured the only way two points on a circle can be
		const double delta = clock_shortest_delta(m_sky_time01, authoritative);
		// converted to REAL seconds through the rate of the phase the CLIENT believes it is in - that is
		// the phase whose pacing produced the disagreement, so it is the rate the disagreement is worth
		const bool in_day = game::is_day_phase(m_sky_time01);
		const double phase_seconds = in_day ? m_sky_day_seconds : m_sky_night_seconds;
		const double phase_span = in_day ? game::day_phase_span : game::night_phase_span;
		const double drift_seconds =
			phase_seconds > 0.0 ? std::abs(delta) * phase_seconds / phase_span : 0.0;
		// A phase disagreement always snaps: pacing against the wrong duration would grow the error.
		const bool phase_disagrees = game::is_day_phase(authoritative) != in_day;
		const bool resync = !had_pace || phase_disagrees || phase_seconds <= 0.0
		    || drift_seconds >= clock_resync_seconds;
		if (resync)
		{
			if (had_pace && drift_seconds >= clock_resync_seconds)
			{
				hb::log::debug("sky: clock resync, t {:.4f} -> {:.4f} ({:.1f}s of world time)", m_sky_time01,
				               authoritative, drift_seconds);
			}
			m_sky_time01 = authoritative;
			m_sky_time_correction = 0.0;
			m_sky_correction_seconds = 0.0;
			return;
		}
		// drift: ease onto the server's value over the window. Replaces any correction still in flight -
		// that one was aimed at an older truth, and this push is the newer one.
		m_sky_time_correction = delta;
		m_sky_correction_seconds = clock_correction_seconds;
	}

	void in_game_screen::apply_pending_weather_for_current_map()
	{
		// map_weather rides the warp's flush, so the destination is usually cached already.
		const auto it = m_pending_weather_by_map.find(m_map_name);
		if (it == m_pending_weather_by_map.end())
		{
			return;
		}
		m_sky_clouds01 = it->second.first / weather_level_max;
		m_sky_weather01 = it->second.second / weather_level_max;
	}

	void in_game_screen::update(double step_seconds)
	{
		// The frame's cursor pick, resolved once here for everything downstream.
		update_cursor_pick();
		// The audio listener rides the camera centre; hearing range follows the view's larger half-extent.
		const double view_half_extent_tiles =
			std::max(m_camera.view_width(), m_camera.view_height()) / 2.0 / tile_pixels;
		m_context.audio.set_listener(m_camera.center_x(), m_camera.center_y(), view_half_extent_tiles);
		update_footstep_sounds(); // fires on animation-frame transitions, so it must run every frame
		// The action bar's top is the windows' drag floor; set per frame since the bar's height follows its scale.
		m_dialogs.set_drag_floor(hud_scale_rect(hud_bar_rect()).y);
		m_dialogs.update(step_seconds, m_context);
		m_npc_bar.update(step_seconds); // typewriter reveal + caret clock + live localization refresh
		// The status row's hover dwell and countdowns, aged here every frame rather than in the draw.
		m_status_icons.update(step_seconds, m_status_icon_hover);
		m_chat.update(step_seconds);    // line ages, the scrollbar's hover fade, the local send cooldown
		m_say.update(step_seconds);     // the overhead lines: ages the live one, then puts the next queued up
		// gentle brightness "breathe" for the action-bar Character button while stat points are unspent (mirrors
		// the Level-Up button pulse in the sheet); ~1.7s period, m_hud_pulse rides 0..1.
		constexpr double pulse_speed = 3.6; // rad/s
		m_hud_pulse_phase += step_seconds * pulse_speed;
		m_hud_pulse = 0.5 + 0.5 * std::sin(m_hud_pulse_phase);
		// Advance the altitude wobble and the world clock, which runs here and is only corrected by pushes.
		m_light.advance(step_seconds);
		advance_world_clock(step_seconds);
#ifdef DEF_CLAUDE_TESTING
		if (m_agent_sky_time_override)
		{
			m_sky_time01 = *m_agent_sky_time_override; // set_time_of_day: the lighting holds this t
		}
#endif
		m_ambient_life_seconds += step_seconds;  // the tree-sway / firefly clock
		advance_bubble(step_seconds);            // HB-0342: the see-through bubble's fade and box
		m_status_aura_seconds += step_seconds;   // the ONE clock every status aura on screen takes its frame from
		if (m_map_light == map_environment::map_light::indoor)
		{
			m_light.set_time_of_day(light_default_time, 0.0);
		}
		else if (m_map_light == map_environment::map_light::night)
		{
			m_light.set_time_of_day(light_night_time, 0.0);
		}
		else
		{
			const double time = m_sky_time01;
			const double wobble = light_default_wobble;
			m_light.set_time_of_day(time, wobble);
		}
		// the weather: the server's per-map levels (map_weather pushes), with the same shelter rule -
		// anywhere without a sky (indoor buildings, underground night maps) sees no clouds or rain
		if (m_map_light == map_environment::map_light::cycle)
		{
			const double clouds = m_sky_clouds01;
			const double weather = m_sky_weather01;
			m_weather.set_levels(clouds, weather);
		}
		else
		{
			m_weather.set_levels(0.0, 0.0);
		}
		m_weather.set_view(m_camera.view_width(), m_camera.view_height());
		m_weather.set_view_origin(m_camera.to_world_x(0), m_camera.to_world_y(0));
		m_weather.set_day_strength(m_light.time_strength()); // warm day shadows, blue night ones
		m_weather.update(step_seconds, rain_ground_probe());
		// The ambiance bed rides the server clock, the weather layers the current map's precipitation.
		const weather_system::flash_light ambient_flash = m_weather.current_flash_light();
		ambient_director::ambient_inputs ambient_in{};
		ambient_in.sky_time01 = m_sky_time01;
		// Outdoor uses the visual weather; indoor the raw server value, so indoor rain is heard, not shown.
		ambient_in.weather01 = (m_map_light == map_environment::map_light::cycle) ? m_weather.weather01()
		                                                                          : m_sky_weather01;
		ambient_in.map_kind = m_map_light;
		ambient_in.flash_active = ambient_flash.strength > 0.0; // a lit flash; a rising edge schedules a strike
		ambient_in.flash_x = ambient_flash.world_x;
		ambient_in.flash_y = ambient_flash.world_y;
		ambient_in.listener_x = m_camera.center_x();
		ambient_in.listener_y = m_camera.center_y();
		m_ambient.update(step_seconds, ambient_in, m_context.audio);
		m_effects.update(step_seconds); // advance + retire any live effect-preview instances
		m_spells.update(step_seconds);  // advance + retire any in-flight spell projectiles
		// feed the open Character window the live appearance + equipped items each frame.
		if (auto* sheet = m_dialogs.find_as<character_sheet_dialog>(dialog_id::character_sheet))
		{
			sheet->set_look(m_player.look());
			sheet->set_items(m_equipped_items);
			// the live banner: our character name, the real faction label (e.g. "Traveler" - no faction state yet),
			// and the current map + tile coordinates.
			sheet->set_identity(m_character, faction_label(m_player.get_faction(), true, m_player.get_engagement(),
			                                               m_player.is_criminal()));
			sheet->set_location(localized_map_name(), m_player.tile_x(), m_player.tile_y());
			character_sheet_dialog::sheet_stats sheet_stats{};
			sheet_stats.level = m_vitals.level;
			sheet_stats.exp = m_vitals.experience;
			sheet_stats.exp_next = m_vitals.experience_next;
			sheet_stats.hp = m_vitals.hp;
			sheet_stats.max_hp = m_vitals.max_hp;
			sheet_stats.mp = m_vitals.mp;
			sheet_stats.max_mp = m_vitals.max_mp;
			sheet_stats.sp = m_vitals.sp;
			sheet_stats.max_sp = m_vitals.max_sp;
			sheet_stats.attributes = m_stats.attributes;
			sheet_stats.unspent_points = m_stats.unspent_points;
			// combat-scaling inputs so the sheet can derive the potential Damage range (bare-hand/weapon roll scaled
			// by STR) and cap the STR ramp - the same formula the server rolls
			sheet_stats.stat_base = hb::shared::net::character_stat_base;
			sheet_stats.stat_cap = m_stats.cap;
			sheet_stats.hand_damage_min = m_stats.hand_damage_min;
			sheet_stats.hand_damage_max = m_stats.hand_damage_max;
			sheet_stats.str_damage_bonus_per_mille = m_stats.str_damage_bonus_per_mille;
			sheet_stats.attack_swing_ms = m_stats.attack_swing_ms;
			sheet_stats.defense_k = m_stats.defense_k;
			sheet_stats.defense_cap_per_mille = m_stats.defense_cap_per_mille;
			// Flat defence from active statuses, summed as the server sums it; an unresolved status adds nothing.
			int status_defense = 0;
			for (const hb::shared::net::active_status_entry& live : m_player_statuses)
			{
				if (const hb::shared::net::status_effect_cache_row* row =
				        m_context.content.status_effect_of(live.status_effect_id))
				{
					status_defense += row->defense_bonus * std::max<int>(1, live.stacks);
				}
			}
			sheet_stats.status_defense_bonus = status_defense;
			sheet->set_stats(sheet_stats);
		}
		// feed the open Level-Up window the live attributes + pool + caps each frame (staging is kept locally in the
		// dialog; a server stats_updated flows in through m_stats and re-syncs it).
		if (auto* allocate = m_dialogs.find_as<stat_allocate_dialog>(dialog_id::stat_allocate))
		{
			allocate->set_state(m_stats.attributes, m_stats.unspent_points, m_stats.cap, m_stats.total_max);
		}
		// feed the open inventory window the live bag items + wearer sex each frame (it is a dialog now; its
		// double-click timer counts down in its own update via the manager).
		if (auto* inv = m_dialogs.find_as<inventory_dialog>(dialog_id::inventory))
		{
			inv->set_items(m_owned_items);
			inv->set_wearer_sex(m_player.look().sex);
		}
		// feed the open Shop window the live wallet + read-outs each frame (the stock and buy-back lists are
		// event-fed by shop_open / shop_state; affordability tints and the Repair-All total track the wallet).
		if (auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop))
		{
			shop->set_wearer_sex(m_player.look().sex);
			shop->set_gold(m_player_gold);
			shop->set_repair_all_cost(m_repair_all_cost);
			shop->set_rates(m_shop_rates);
			shop->set_skip_sell_confirm(m_context.game.shop_skip_sell_confirm);
		}
		else if (m_shop_npc_guid != 0)
		{
			// The user closed the shop window: leave the keeper. Server ends clear the guid first.
			send_npc_leave_request(m_shop_npc_guid);
			m_shop_npc_guid = 0;
			m_shop_stock.clear();
			m_shop_sold.clear();
		}
		// The user closed a studying book: leave the teacher (magic-shop.md 5c.1).
		if (m_spell_shop_npc_guid != 0 && !m_dialogs.is_open(dialog_id::spell_book))
		{
			send_npc_leave_request(m_spell_shop_npc_guid);
			end_spell_study(true);
		}
		// Reconcile the minimap's open state with the setting; the single place the toggle takes effect.
		const bool want_minimap = m_context.game.show_minimap && !m_minimap.is_empty();
		if (want_minimap != m_dialogs.is_open(dialog_id::minimap))
		{
			want_minimap ? m_dialogs.open(dialog_id::minimap) : m_dialogs.close(dialog_id::minimap);
		}
		// feed the minimap window the live facing each step; render() feeds the position (feed_map_windows_player)
		if (auto* mm = m_dialogs.find_as<minimap_dialog>(dialog_id::minimap))
		{
			mm->set_facing(static_cast<int>(m_player.facing()));
		}
		// feed the open big map the live facing / map name each step (it draws the same LOD pyramid)
		if (auto* bm = m_dialogs.find_as<bigmap_dialog>(dialog_id::big_map))
		{
			bm->set_facing(static_cast<int>(m_player.facing()));
			bm->set_map_name(localized_map_name());
		}
		// the spawned player is a live entity: advance its animation clock so it idles like
		// any other entity. (Movement/input and the camera arrive with the full game loop.)
		m_player.advance(step_seconds);
		// The swing busy window: the swing plus a recovery hold, then the stance's stand pose.
		m_player_flinch_seconds = std::max(0.0, m_player_flinch_seconds - step_seconds); // stagger timer (move lock)
		m_cast_lock_seconds = std::max(0.0, m_cast_lock_seconds - step_seconds); // spell cast hold (stationary lock)
		// The local wind-up's backstop for a cast that never resolves (a refusal, a disconnect).
		if (m_server_cast_seconds > 0.0)
		{
			m_server_cast_seconds = std::max(0.0, m_server_cast_seconds - step_seconds);
			if (m_server_cast_seconds <= 0.0)
			{
				// Dropped, not stopped: the circle and the voice finish on their own (spells.md 4.82).
				m_charge_effect = invalid_effect_handle;
				m_charge_voice = invalid_voice_handle;
				if (!m_player_dead)
				{
					m_player.start_rest();
				}
			}
		}
		// Remote wind-ups run for their server-named cast_ms; this owns only the pose and the state.
		for (auto& [object_id, remote] : m_remote_entities)
		{
			if (remote.charge_seconds_left <= 0.0)
			{
				continue;
			}
			remote.charge_seconds_left = std::max(0.0, remote.charge_seconds_left - step_seconds);
			if (remote.charge_seconds_left <= 0.0 && remote.sim != nullptr && !remote.dead)
			{
				remote.sim->start_rest();
				remote.charge_effect = invalid_effect_handle; // paced to the window: it is finishing on its own
			}
		}
		// age the remembered beat schedules and retire the ones no hit can still refer to
		for (resolved_cast& cast : m_resolved_casts)
		{
			cast.age_seconds += step_seconds;
		}
		std::erase_if(m_resolved_casts, [](const resolved_cast& cast)
		{ return cast.age_seconds >= spell_cast_memory_seconds; });
		// the book's source changed - a spell was learned, or the spells cache was delivered/refreshed
		if (m_spell_book_dirty || m_context.content.generation() != m_spell_cache_generation)
		{
			m_spell_cache_generation = m_context.content.generation();
			refresh_spell_book();
		}
		// the footprint cache arrived or changed under the streamed objects: re-block them from the fresh rows
		if (m_context.content.generation() != m_footprint_cache_generation)
		{
			refresh_object_footprints();
		}
		m_pickup_cooldown_seconds = std::max(0.0, m_pickup_cooldown_seconds - step_seconds); // pickup anti-spam
		m_notice_seconds = std::max(0.0, m_notice_seconds - step_seconds); // action-rejection notice fade-out
		// A held button's action follows the cursor; right takes priority when both are down.
		if (m_right_held)
		{
			update_held_right_action();
		}
		else if (m_left_held)
		{
			update_held_left_action();
		}
		if (m_pickup_held)
		{
			begin_pickup(); // self-gates on cooldown / busy; drains the tile's stack while the button is held
		}
		m_grab_anim_timer += step_seconds; // grab-hand cursor animation clock (wraps every two frame intervals)
		if (m_grab_anim_timer >= grab_anim_frame_interval * 2.0)
		{
			m_grab_anim_timer -= grab_anim_frame_interval * 2.0;
		}
		// Ground labels: toggle mode flips on a clean Alt tap only, never on an Alt+click.
		const bool alt_now = m_context.alt_down;
		if (alt_now && !m_prev_alt_down)
		{
			m_alt_click_since_press = false; // Alt just pressed: start watching for a click during the hold
		}
		if (m_context.game.ground_names != ground_names_mode::toggle)
		{
			m_ground_names_toggled = false; // hold mode (or any non-toggle): the latch is dormant / reset
		}
		else if (!alt_now && m_prev_alt_down && !m_alt_click_since_press)
		{
			m_ground_names_toggled = !m_ground_names_toggled; // a clean Alt tap flips the labels
		}
		m_prev_alt_down = alt_now;

		// ease the vital bars toward their true fill so HP/MP/SP/hunger slide rather than snap on a hit/heal
		{
			const std::array<int, vital_bar_count> cur{m_vitals.hp, m_vitals.mp, m_vitals.sp, m_vitals.hunger};
			const std::array<int, vital_bar_count> max{m_vitals.max_hp, m_vitals.max_mp, m_vitals.max_sp,
			                                           m_vitals.max_hunger};
			for (std::size_t i = 0; i < vital_bar_count; ++i)
			{
				const double target =
					max[i] > 0 ? std::clamp(static_cast<double>(cur[i]) / max[i], 0.0, 1.0) : 0.0;
				if (m_vital_fill[i] < 0.0)
				{
					m_vital_fill[i] = target; // first frame: snap (no slide-in from empty)
				}
				else
				{
					m_vital_fill[i] += (target - m_vital_fill[i]) * std::min(1.0, step_seconds * vital_fill_ease_rate);
					if (std::abs(target - m_vital_fill[i]) < vital_fill_snap_epsilon)
					{
						m_vital_fill[i] = target; // the ease can never close the last ulp on its own
					}
				}
			}
		}
		if (m_swing_busy_seconds > 0.0)
		{
			m_swing_busy_seconds = std::max(0.0, m_swing_busy_seconds - step_seconds);
			if (m_swing_busy_seconds <= 0.0 && !m_player.is_moving())
			{
				const auto act = static_cast<game::entity_action>(m_player.action());
				// a finished swing, hit-flinch, OR pickup settles back into the stance's stand pose
				if (act == game::entity_action::attack_peace || act == game::entity_action::attack_combat ||
				    act == game::entity_action::hit || act == game::entity_action::pickup)
				{
					m_player.start_rest(); // settle into the current stance's stand pose (stance-aware)
				}
			}
		}

		// Dash afterimage: capture while sliding in, collapse fast from the down-strike on.
		const auto collapse_oldest = [&]()
		{
			m_ghost_collapse_timer += step_seconds;
			if (m_ghost_collapse_timer >= ghost_collapse_interval_seconds && !m_ghost_trail.empty())
			{
				m_ghost_collapse_timer = 0.0;
				m_ghost_trail.erase(m_ghost_trail.begin());
			}
		};
		if (m_player.is_lunging() && m_player.animation_step() < dash_strike_frame)
		{
			// still sliding in (pre-strike): capture the moving pose
			m_ghost_capture_timer += step_seconds;
			m_ghost_collapse_timer = 0.0; // hold the collapse until the strike
			if (m_ghost_capture_timer >= ghost_capture_interval_seconds)
			{
				m_ghost_capture_timer = 0.0;
				const world_point p = entity_render_center(m_player, 0.0, tile_pixels);
				// only capture if the player actually moved since the last sample (so the trail spans the slide)
				const bool moved = m_ghost_trail.empty() ||
				                   std::abs(p.x - m_ghost_trail.back().world_x) > ghost_capture_min_move_pixels ||
				                   std::abs(p.y - m_ghost_trail.back().world_y) > ghost_capture_min_move_pixels;
				if (moved)
				{
					m_ghost_trail.push_back({p.x, p.y, m_player.action(), m_player.animation_frame()});
					if (m_ghost_trail.size() > ghost_max_samples)
					{
						m_ghost_trail.erase(m_ghost_trail.begin());
					}
				}
			}
		}
		else if (!m_ghost_trail.empty())
		{
			// reached the down-strike (or the lunge ended): collapse the trail fast into the player
			m_ghost_capture_timer = ghost_capture_interval_seconds; // next lunge captures immediately on start
			collapse_oldest();
		}
		// remote entities run the same clock so their slides and animations stay smooth between updates
		for (auto& remote : m_remote_entities)
		{
			remote.second.sim->advance(step_seconds);
			// a slain creature's corpse fades out once the server retired it (entity_vanished started the fade)
			if (remote.second.fade_elapsed >= 0.0)
			{
				remote.second.fade_elapsed += step_seconds;
				continue; // a corpse neither chases the swing-recovery below nor needs anything else
			}
			// A finished one-shot returns an entity to standing (players too); a corpse holds its last frame.
			if (!remote.second.sim->is_moving() && remote.second.sim->action_finished())
			{
				if (remote.second.is_creature)
				{
					const auto act = static_cast<game::creature_action>(remote.second.sim->action());
					if (act == game::creature_action::attack || act == game::creature_action::hit)
					{
						remote.second.sim->start_action(
							static_cast<std::uint8_t>(game::creature_action::stand));
					}
				}
				else
				{
					const auto act = static_cast<game::entity_action>(remote.second.sim->action());
					const bool one_shot_over = act == game::entity_action::attack_peace ||
					                           act == game::entity_action::attack_combat ||
					                           act == game::entity_action::hit ||
					                           act == game::entity_action::pickup;
					const bool revived = act == game::entity_action::dying && !remote.second.dead;
					if (one_shot_over || revived)
					{
						// start_rest(), not a forced peace stand: the remote's own combat stance decides the
						// pose it settles into (entity_status_changed keeps that stance current)
						remote.second.sim->start_rest();
					}
				}
			}
		}
		// retire corpses whose fade-out has completed (separate pass: cannot erase during the range-for above)
		std::erase_if(m_remote_entities, [](const auto& entry)
		{
			return entry.second.fade_elapsed >= corpse_fade_seconds;
		});

		// Fire a queued attack once settled, in reach and not mid-swing.
		if (m_pending_attack_id != 0)
		{
			const auto found = m_remote_entities.find(m_pending_attack_id);
			if (found == m_remote_entities.end() || !attackable_target(found->second))
			{
				// target gone, dead, or no longer attackable. With force-attack a LATCH rather than a held key,
				// this no longer fires just because Ctrl came up somewhere during a four-tile approach.
				m_pending_attack_id = 0;
			}
			else
			{
				const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(),
				                                           found->second.sim->tile_x(),
				                                           found->second.sim->tile_y());
				const int max_reach =
					(m_pending_attack_type == attack_type_critical) ? m_crit_attack_range : hand_reach_tiles;
				if (!m_player.is_moving() && m_swing_busy_seconds <= 0.0)
				{
					if (reach >= hand_reach_tiles && reach <= max_reach)
					{
						begin_attack(m_pending_attack_id, m_pending_attack_type);
						m_pending_attack_id = 0;
					}
					else if (m_path_index >= m_path.size() && !m_has_move_goal)
					{
						m_pending_attack_id = 0; // arrived as close as we could but still not in reach: give up
					}
				}
			}
		}

		// Fire a queued talk once in conversation range, and stop walking.
		if (m_pending_interact_id != 0)
		{
			const auto found = m_remote_entities.find(m_pending_interact_id);
			if (found == m_remote_entities.end() || !npc_interactable(found->second))
			{
				m_pending_interact_id = 0; // target gone or no longer talkable
			}
			else
			{
				const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(),
				                                           found->second.sim->tile_x(),
				                                           found->second.sim->tile_y());
				if (!m_player.is_moving())
				{
					if (reach <= game::npc_interaction_range_tiles)
					{
#ifdef DEF_CLAUDE_TESTING
						agent_walk_hint("in_range");
#endif
						m_path.clear();
						m_path_index = 0;
						m_has_move_goal = false;
						send_npc_interact_request(m_pending_interact_id);
						m_pending_interact_id = 0;
					}
					else if (m_path_index >= m_path.size() && !m_has_move_goal)
					{
						m_pending_interact_id = 0; // walked as close as possible but still out of range: give up
					}
				}
			}
		}
		update_pending_object_use();


		// Hold-to-attack: the next swing as soon as the player is ready.
		if (m_attack_target_id != 0 && m_pending_attack_id == 0)
		{
			const auto found = m_remote_entities.find(m_attack_target_id);
			if (found == m_remote_entities.end() || !attackable_target(found->second))
			{
				m_attack_target_id = 0; // target gone, dead, or no longer attackable
			}
			else
			{
				const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(),
				                                           found->second.sim->tile_x(),
				                                           found->second.sim->tile_y());
				const int max_reach =
					(m_attack_target_type == attack_type_critical) ? m_crit_attack_range : hand_reach_tiles;
				if (reach >= hand_reach_tiles && reach <= max_reach && !m_player.is_moving() &&
				    m_swing_busy_seconds <= 0.0)
				{
					begin_attack(m_attack_target_id, m_attack_target_type);
				}
			}
		}

		// the recoil sounds already scheduled count down first, so a recoil the loop below starts begins next frame
		update_recoil_sounds(step_seconds);

		// impact-synced damage numbers: count each scheduled number down and spawn it when the swing's strike
		// lands, anchored to the target's CURRENT head (it may have shifted a tile during the wind-up)
		for (auto it = m_pending_impacts.begin(); it != m_pending_impacts.end();)
		{
			it->remaining_seconds -= step_seconds;
			if (it->remaining_seconds > 0.0)
			{
				++it;
				continue;
			}
			game::entity* target = nullptr;
			bool target_is_creature = false;
			bool target_dead = false;
			if (it->target_id == m_player.id())
			{
				target = &m_player;
				target_dead = m_player_dead;
			}
			else
			{
				const auto found = m_remote_entities.find(it->target_id);
				if (found != m_remote_entities.end())
				{
					target = found->second.sim.get();
					target_is_creature = found->second.is_creature;
					target_dead = found->second.dead;
				}
			}
			if (target != nullptr)
			{
				const world_point foot = entity_render_center(*target, 0.0, tile_pixels);
				// the KIND picks the mask: a player anchored through the creature masks fell back to a fixed
				// -32 (or measured some other creature's art), so the number appeared at a guessed height
				const double head_y = foot.y + m_hitmask.silhouette_top(*target, !target_is_creature);
				// Two anchors (user, 2026-09-06): damage above the head, a heal at the pool position (render centre).
				const double readout_y = it->is_heal ? foot.y : head_y;
				// only a blow the local player dealt or took reads out a number (see the queue site); the
				// flinch below is deliberately NOT gated, so a bystander still sees the target recoil
				if (it->show_number)
				{
					// A spell impact takes the spell readout (from_spell, never the element: 0 is Magic, 4.73b);
					// a label or a splash forces it too, since the melee readout knows neither.
					if (it->evade != evade_source::none)
					{
						spawn_evade_word(*it, foot.x, readout_y);
					}
					else if (it->from_spell || it->splash || !it->label.empty())
					{
						spawn_spell_number(it->target_id, it->amount, foot.x, readout_y, it->from_spell,
						                   it->element, it->label, it->is_heal, it->splash);
					}
					else
					{
						spawn_damage_number(it->target_id, it->amount, foot.x, readout_y, it->is_heal);
					}
				}
				// Flinch at the impact, never a dead target; spells that did no damage cleared `flinch` at the
				// producer.
				if (!target_dead && it->flinch)
				{
					if (target_is_creature)
					{
						target->start_action(static_cast<std::uint8_t>(game::creature_action::hit));
					}
					else if (target->start_action(static_cast<std::uint8_t>(game::entity_action::hit)) &&
					         target == &m_player)
					{
						m_player_flinch_seconds = m_player.action_duration(m_player.action());
						m_swing_busy_seconds = m_player_flinch_seconds; // also blocks attacks during the flinch
					}
					// ...and its sounds restart with it: a spell's recoil schedules the thud and the voice, and any recoil
					// drops what the target's previous one had still to play (restart_recoil_sounds).
					restart_recoil_sounds(*target, target_is_creature, it->hit_sounds);
				}
			}
			it = m_pending_impacts.erase(it);
		}
		update_damage_numbers(step_seconds); // age + retire the floating combat numbers
		// The status key audit runs when the content cache generation moves, not at world entry.
		if (m_status_key_audit_generation != m_context.content.generation())
		{
			audit_status_key_bindings();
		}
		// Advance the status overlay fades (spells.md 4.47) once per frame for every entity.
		for (auto& remote : m_remote_entities)
		{
			// ONE CALL PER LAYER (status_body_layer, spells.md 4.76): the winning treatment, then the veil over it
			advance_status_overlay(remote.second.statuses, remote.second.statuses_revision,
			                       remote.second.statuses_received_at, status_body_layer::treatment, remote.second.dead,
			                       remote.second.status_fade, step_seconds);
			advance_status_overlay(remote.second.statuses, remote.second.statuses_revision,
			                       remote.second.statuses_received_at, status_body_layer::veil, remote.second.dead,
			                       remote.second.status_veil_fade, step_seconds);
		}
		// The agent preview replaces only the local body's resolution, on its own layer only.
		for (const status_body_layer layer : {status_body_layer::treatment, status_body_layer::veil})
		{
			status_overlay_fade& fade =
				layer == status_body_layer::veil ? m_player_status_veil_fade : m_player_status_fade;
#ifdef DEF_CLAUDE_TESTING
			if (m_agent_preview_overlay != nullptr && m_agent_preview_overlay->layer() == layer)
			{
				advance_status_preview(fade, step_seconds);
				continue;
			}
#endif
			advance_status_overlay(m_player_statuses, m_player_statuses_revision, m_player_statuses_received_at,
			                       layer, m_player_dead, fade, step_seconds);
		}
		// count down the brief "Shadows: <mode>" label shown after the 'o' toggle
		if (m_shadow_label_seconds > 0.0)
		{
			m_shadow_label_seconds = std::max(0.0, m_shadow_label_seconds - step_seconds);
		}
#ifdef DEF_CLAUDE_TESTING
		// Apply the dev view-state (zoom, free cam, minimap LOD) from game_settings, once per change.
		if (std::abs(m_context.game.debug_camera_zoom - m_camera_zoom) > 0.001f)
		{
			apply_camera_zoom(m_context.game.debug_camera_zoom);
		}
		if (m_context.game.debug_free_cam != m_free_cam)
		{
			m_free_cam = m_context.game.debug_free_cam;
			if (m_free_cam)
			{
				m_camera.set_free_position(m_camera.center_x(), m_camera.center_y());
			}
			else
			{
				m_camera.follow(m_player);
			}
		}
		if (!m_minimap.is_empty() && m_context.game.debug_minimap_zoom != static_cast<int>(m_minimap.zoom()))
		{
			m_minimap.set_zoom(static_cast<minimap_zoom>(
				std::clamp(m_context.game.debug_minimap_zoom, 0, static_cast<int>(minimap_zoom::zoomed_in))));
			m_context.game.debug_minimap_zoom = static_cast<int>(m_minimap.zoom()); // reconcile to the applied mode
		}
#endif
		// Neither a pre-spawn failure nor a post-spawn drop has anything left to simulate: the world/warp/
		// click-to-move updates below all assume a live connection and an entered player.
		if (m_phase == phase::failed || m_phase == phase::disconnected)
		{
			return;
		}

		// The teleport fade: swap maps at the fade-out midpoint; movement is locked throughout.
		if (m_warp_fade == warp_fade::out)
		{
			m_warp_fade_seconds += step_seconds;
			if (m_warp_fade_seconds >= warp_fade_out_seconds)
			{
				apply_warp(m_pending_warp); // swap maps hidden behind full black
				m_warp_fade = warp_fade::in;
				m_warp_fade_seconds = 0.0;
			}
		}
		else if (m_warp_fade == warp_fade::in)
		{
			m_warp_fade_seconds += step_seconds;
			if (m_warp_fade_seconds >= warp_fade_in_seconds)
			{
				m_warp_fade = warp_fade::none;
			}
		}

		// Walk the path; a held button re-paths toward the cursor; right-hold faces it. Skipped while warping.
#ifdef DEF_CLAUDE_TESTING
		agent_walk_watch(); // before this frame's step, so it settles what the last one left (a warp fade included)
#endif
		update_move_hold(step_seconds); // HB-0354: this frame's swing / cast edge, before any step is decided
		if (m_phase == phase::entered && m_warp_fade == warp_fade::none)
		{
			advance_along_path();

			// a held button waits out a gated stretch, then re-paths at once (no second click, HB-0354)
			if (m_mouse_held && !m_right_held && movement_gate() != move_gate::none)
			{
				m_repath_timer_seconds = repath_interval_seconds;
			}
			// continuous move while the LEFT button is held - but a held right button (a stop command) wins,
			// so we never re-issue movement while the player is being told to stop/turn.
			else if (m_mouse_held && !m_right_held)
			{
				m_repath_timer_seconds += step_seconds;
				if (m_repath_timer_seconds >= repath_interval_seconds)
				{
					m_repath_timer_seconds = 0.0;
					// Mirror first, then compare with the goal, which is already mirrored.
					const game::tile_coord cursor =
						illusion_mirror_goal(tile_at_screen(m_context.mouse_x, m_context.mouse_y));
					// reuse the current path when the goal tile is unchanged (cheap; the full prefix-splice
					// optimization is deferred - see decisions.md)
					if (!m_has_move_goal || cursor.x != m_move_goal.x || cursor.y != m_move_goal.y)
					{
						issue_move_to(cursor.x, cursor.y);
					}
				}
			}

			// Right-hold faces the cursor only while stopped and not engaging a target.
			if (m_right_held && !m_player.is_moving() && m_attack_target_id == 0)
			{
				m_facing_timer_seconds += step_seconds;
				if (m_facing_timer_seconds >= facing_throttle_seconds)
				{
					m_facing_timer_seconds = 0.0;
					face_cursor(m_context.mouse_x, m_context.mouse_y);
				}
			}
		}
	}

	void in_game_screen::poll_network()
	{
		if (m_connection_closed_on_purpose)
		{
			return; // we left the world: nothing more arrives, and the closed link is not a lost one
		}
		// Probe the server clock and latency; the network thread stamps the send and the reply, so the ping
		// is the wire round trip rather than whole frames.
		if (m_connection.is_established()
		    && (m_server_time_token == 0
		        || std::chrono::duration<double>(std::chrono::steady_clock::now() - m_server_time_sent_at).count()
		               >= server_time_probe_interval_seconds))
		{
			++m_server_time_token;
			hb::shared::net::server_time_request request;
			request.client_token = m_server_time_token;
			// stamped before the hand-over: the network thread may have written it by the time queue returns
			m_server_time_sent_at = std::chrono::steady_clock::now();
			m_connection.queue(request.serialize());
		}

		std::vector<hb::shared::net::message> received;
		const bool alive = m_connection.pump(received);
		// A warp swap just completed: replay the buffered AOI ahead of this pump's messages.
		if (m_warp_replay_ready)
		{
			received.insert(received.begin(), m_warp_aoi_buffer.begin(), m_warp_aoi_buffer.end());
			m_warp_aoi_buffer.clear();
			m_warp_replay_ready = false;
		}
		for (const auto& incoming : received)
		{
			const auto id = hb::shared::net::peek_message_id(incoming);
			// Content cache handshake or live push; re-localizes names next frame, in any phase.
			if (id == hb::shared::net::message_id::cache_sync_response)
			{
				if (const auto response = hb::shared::net::cache_sync_response::deserialize(incoming))
				{
					m_context.content.apply(*response);
				}
				continue;
			}
			if (id == hb::shared::net::message_id::cache_update)
			{
				if (const auto update = hb::shared::net::cache_update::deserialize(incoming))
				{
					m_context.content.apply(*update);
				}
				continue;
			}
			// The rules follow world_enter_response and re-arrive on a config reload, so handle them in any phase.
			if (id == hb::shared::net::message_id::world_rules)
			{
				if (const auto rules = hb::shared::net::world_rules::deserialize(incoming))
				{
					apply_world_rules(*rules);
				}
				continue;
			}
			// The spell book arrives in the entry burst, so handle it in any phase. Additive, never revoked (4.17).
			if (id == hb::shared::net::message_id::spell_learned)
			{
				if (const auto learned = hb::shared::net::spell_learned::deserialize(incoming))
				{
					if (static_cast<hb::shared::game::spell_learn_result>(learned->result) ==
					    hb::shared::game::spell_learn_result::learned)
					{
						if (m_learned_spells.insert(learned->spell_id).second)
						{
							m_spell_book_dirty = true;
							// Auto-advance fires on this trigger only (magic-shop.md 5c.1).
							m_spell_study_advance_pending = true;
						}
					}
#ifdef DEF_CLAUDE_TESTING
					journal_record(journal_channel::state_player, "spell_learned", [&](journal_fields& fields)
					{
						fields.add("spell", learned->spell_id)
							.add("result", static_cast<int>(learned->result))
							.add("known", m_learned_spells.size());
					});
#endif
					// Speak only the answer to our own pending learn, matched by id.
					if (m_pending_learn_spell_id != 0 && learned->spell_id == m_pending_learn_spell_id)
					{
						m_pending_learn_spell_id = 0;
						announce_spell_learn_result(learned->spell_id,
						                            static_cast<hb::shared::game::spell_learn_result>(learned->result));
					}
				}
				continue;
			}
			if (m_phase == phase::connecting)
			{
				const auto spawn = hb::shared::net::world_enter_response::deserialize(incoming);
				if (!spawn.has_value())
				{
					continue;
				}
				if (spawn->result == hb::shared::net::world_enter_result::ok)
				{
					apply_spawn(*spawn);
				}
				else
				{
					hb::log::warning("world entry denied (result {})", static_cast<int>(spawn->result));
					mark_enter_failed(enter_refusal_reason_id(spawn->result));
				}
				continue;
			}
			if (m_phase == phase::entered)
			{
				// During a warp fade-out, buffer the new map's AOI for replay after the swap.
				if (m_warp_fade == warp_fade::out && id && is_streamed_aoi(*id))
				{
					m_warp_aoi_buffer.push_back(incoming);
					continue;
				}
				// Mid-teleport, drop movement reconciliation: it refers to a pre-warp step.
				if (m_warp_fade != warp_fade::none &&
				    (id == hb::shared::net::message_id::move_confirm ||
				     id == hb::shared::net::message_id::move_reject))
				{
					continue;
				}
				// reconcile predicted movement against the server's verdict
				if (id == hb::shared::net::message_id::move_confirm)
				{
					if (m_unconfirmed_moves > 0)
					{
						--m_unconfirmed_moves; // the prediction held; retire one in-flight step
					}
					m_timed_reject_retries = 0; // a step got through: the timed-reject retry budget starts over
				}
				else if (id == hb::shared::net::message_id::move_reject)
				{
					if (const auto reject = hb::shared::net::move_reject::deserialize(incoming))
					{
						reconcile_reject(reject->x, reject->y, reject->direction, reject->reason);
					}
				}
				// remote entities streamed from the server's interest area
				else if (id == hb::shared::net::message_id::entity_appeared)
				{
					if (const auto appeared = hb::shared::net::entity_appeared::deserialize(incoming))
					{
						const bool is_creature = appeared->kind == hb::shared::net::entity_kind::creature;
						remote_entity& remote = m_remote_entities[appeared->object_id];
						remote.is_creature = is_creature;
						if (is_creature)
						{
							// build the right shared subclass for this art (amphis -> amphis, else creature)
							remote.sim = game::make_entity(m_context.entity_registry, appeared->display_id);
							// key its animation clock to the real per-action frame counts of its pak, so
							// frame_index strides by the true sheet width (else the facing is wrong)
							m_context.creatures.configure_entity(*remote.sim);
							// The attack animation keeps its speed; the gap between strikes is the server's attack
							// cadence. A fresh creature already stands; no appearance to apply.
						}
						else
						{
							auto player = std::make_unique<game::player>();
							player->look() = appeared->look;
							player->set_attack_swing_seconds(m_attack_swing_seconds); // world-wide (HB-0315)
							player->start_action(game::entity_action::stand_peace);
							remote.sim = std::move(player);
							remote.worn = worn_to_panel_items(appeared->worn); // seed the worn-overlay cache
						}
						remote.display_name = appeared->name;      // the player's name (empty for creatures)
						remote.creature_id = appeared->creature_id; // creatures: keys the localized name in the cache
						remote.sim->set_id(appeared->object_id);
						remote.sim->set_tile(static_cast<std::int16_t>(appeared->x),
						                     static_cast<std::int16_t>(appeared->y));
						remote.sim->set_direction(appeared->direction);
						// identity for relationship() (nameplate color + cursor). faction + invulnerable live on
						// every entity; engagement + criminal are player-only (set on the player subclass).
						remote.sim->set_faction(static_cast<game::faction>(appeared->faction));
						remote.sim->set_invulnerable(appeared->invulnerable != 0);
						if (!is_creature)
						{
							auto* remote_player = static_cast<game::player*>(remote.sim.get());
							remote_player->set_engagement(static_cast<game::engagement>(appeared->engagement));
							remote_player->set_criminal_count(appeared->criminal_count);
						}
						// Streamed in as a corpse: flag it dead and hold the dying pose.
						if (appeared->dead != 0)
						{
							remote.dead = true;
							remote.sim->start_action(is_creature
							                             ? static_cast<std::uint8_t>(game::creature_action::dying)
							                             : static_cast<std::uint8_t>(game::entity_action::dying));
						}
						hb::log::info("remote {} appeared: object {} (display {}) at ({},{})",
						              is_creature ? "creature" : "player", appeared->object_id,
						              appeared->display_id, appeared->x, appeared->y);
#ifdef DEF_CLAUDE_TESTING
						frame_timing::get().note(frame_mark::entities_appeared);
						journal_record(journal_channel::state_entity, "entity_appeared", [&](journal_fields& fields)
						{
							fields.add("object_id", appeared->object_id)
								.add("kind", is_creature ? "creature" : "player")
								.add("display_id", appeared->display_id)
								.add("name", remote.display_name)
								.add("creature_id", remote.creature_id)
								.add("x", appeared->x)
								.add("y", appeared->y)
								.add("dead", appeared->dead != 0);
						});
#endif
					}
				}
				else if (id == hb::shared::net::message_id::entity_moved)
				{
					if (const auto moved = hb::shared::net::entity_moved::deserialize(incoming))
					{
						const auto found = m_remote_entities.find(moved->object_id);
						if (found != m_remote_entities.end())
						{
							found->second.sim->slide_to(static_cast<std::int16_t>(moved->x),
							                            static_cast<std::int16_t>(moved->y),
							                            static_cast<game::direction>(moved->direction),
							                            moved->running != 0);
							hb::log::debug("remote entity moved: object {} -> ({},{})", moved->object_id,
							               moved->x, moved->y);
#ifdef DEF_CLAUDE_TESTING
							journal_entity_moved(moved->object_id, moved->x, moved->y, moved->running != 0);
#endif
						}
					}
				}
				else if (id == hb::shared::net::message_id::entity_vanished)
				{
					if (const auto vanished = hb::shared::net::entity_vanished::deserialize(incoming))
					{
						const auto found = m_remote_entities.find(vanished->object_id);
						if (found != m_remote_entities.end() && found->second.dead &&
						    found->second.fade_elapsed < 0.0)
						{
							// a slain creature or player the server is retiring: fade the corpse out (update()
							// removes it when the fade completes) rather than popping it instantly
							found->second.fade_elapsed = 0.0;
							hb::log::info("remote entity {} retired (corpse fading)", vanished->object_id);
#ifdef DEF_CLAUDE_TESTING
							journal_entity_left(vanished->object_id, "retired");
#endif
						}
						else
						{
							// A live entity that left our interest area: drop it at once, with its rune circle
							// (IS-0011).
							if (found != m_remote_entities.end())
							{
								end_remote_charge(found->second);
							}
							m_remote_entities.erase(vanished->object_id);
							hb::log::info("remote entity vanished: object {}", vanished->object_id);
#ifdef DEF_CLAUDE_TESTING
							journal_entity_left(vanished->object_id, "out_of_view");
#endif
						}
					}
				}
				else if (id == hb::shared::net::message_id::entity_stopped)
				{
					if (const auto stopped = hb::shared::net::entity_stopped::deserialize(incoming))
					{
						const auto found = m_remote_entities.find(stopped->object_id);
						if (found != m_remote_entities.end())
						{
							found->second.sim->start_rest(); // movement ended: leave the walk animation
							hb::log::debug("remote entity stopped: object {}", stopped->object_id);
#ifdef DEF_CLAUDE_TESTING
							journal_entity_stopped(stopped->object_id, found->second.sim->tile_x(),
							                       found->second.sim->tile_y());
#endif
						}
					}
				}
				else if (id == hb::shared::net::message_id::entity_facing_changed)
				{
					// An entity turned in place: facing only, no walk and no slide reset; applied live during a warp.
					if (const auto turned = hb::shared::net::entity_facing_changed::deserialize(incoming))
					{
						const bool is_self = turned->object_id == m_player.id();
						if (is_self)
						{
							// Our own turn's echo is adopted only while we are not driving the facing with a held right
							// button.
							if (!m_right_held)
							{
								m_player.set_direction(turned->direction);
							}
						}
						else if (const auto found = m_remote_entities.find(turned->object_id);
						         found != m_remote_entities.end())
						{
							found->second.sim->set_direction(turned->direction);
						}
						hb::log::debug("entity {} turned to face {}", turned->object_id,
						               static_cast<int>(turned->direction));
#ifdef DEF_CLAUDE_TESTING
						journal_entity_facing(turned->object_id, turned->direction, is_self);
#endif
					}
				}
				else if (id == hb::shared::net::message_id::entity_equipment_updated)
				{
					if (const auto changed = hb::shared::net::entity_equipment_updated::deserialize(incoming))
					{
						// a visible player equipped/unequipped: override its cached worn overlay (full replace)
						const auto found = m_remote_entities.find(changed->object_id);
						if (found != m_remote_entities.end())
						{
							found->second.worn = worn_to_panel_items(changed->worn);
							hb::log::debug("remote entity {} equipment updated ({} worn)", changed->object_id,
							               changed->worn.size());
#ifdef DEF_CLAUDE_TESTING
							journal_entity_equipment(changed->object_id, changed->worn.size());
#endif
						}
					}
				}
				else if (id == hb::shared::net::message_id::entity_status_changed)
				{
					// A visible entity's mutable identity or stance changed; the whole set arrives, so assign it.
					if (const auto status = hb::shared::net::entity_status_changed::deserialize(incoming))
					{
						const bool is_self = status->object_id == m_player.id();
						game::entity* subject = nullptr;
						remote_entity* remote = nullptr;
						if (is_self)
						{
							subject = &m_player;
						}
						else
						{
							const auto found = m_remote_entities.find(status->object_id);
							if (found != m_remote_entities.end())
							{
								remote = &found->second;
								subject = found->second.sim.get();
							}
						}
						if (subject != nullptr)
						{
							subject->set_faction(static_cast<game::faction>(status->faction));
							// Engagement and criminal are player-only state.
							if (is_self || (remote != nullptr && !remote->is_creature))
							{
								auto& as_player = static_cast<game::player&>(*subject);
								as_player.set_engagement(static_cast<game::engagement>(status->engagement));
								as_player.set_criminal_count(status->criminal_count);
								// The peace/combat pose; set_combat_stance swaps variants mid-slide without a hitch.
								const bool combat = status->combat_stance != 0;
								if (as_player.is_combat_stance() != combat)
								{
									as_player.set_combat_stance(combat);
								}
							}
							// Dead / revived: the only channel for either on a remote.
							const bool now_dead = status->dead != 0;
							if (remote != nullptr && now_dead != remote->dead)
							{
								remote->dead = now_dead;
								if (now_dead)
								{
									remote->fade_elapsed = -1.0; // a fresh body: not retired, so not fading
									subject->start_action(
										remote->is_creature
											? static_cast<std::uint8_t>(game::creature_action::dying)
											: static_cast<std::uint8_t>(game::entity_action::dying));
								}
								else
								{
									// Revived: stop the corpse fade and stand up once the dying one-shot has finished.
									remote->fade_elapsed = -1.0;
									subject->start_rest();
								}
							}
							else if (is_self && now_dead != m_player_dead)
							{
								// Our own live/dead state is authoritative both ways now: Resurrection revives in place
								// with no warp.
								if (now_dead)
								{
									mark_local_player_dead();
								}
								else if (m_warp_fade == warp_fade::none)
								{
									// Not during a warp: the Revive button's path stands the body up at the fade
									// midpoint.
									mark_local_player_revived();
								}
							}
						}
#ifdef DEF_CLAUDE_TESTING
						journal_entity_status(*status, is_self);
#endif
					}
				}
				else if (id == hb::shared::net::message_id::attack_event)
				{
					if (const auto event = hb::shared::net::attack_event::deserialize(incoming))
					{
						// locate the attacker + target among the local player and the streamed remotes
						const auto find_remote = [&](std::uint32_t obj_id) -> remote_entity*
						{
							const auto found = m_remote_entities.find(obj_id);
							return found != m_remote_entities.end() ? &found->second : nullptr;
						};
						remote_entity* attacker_remote =
							event->attacker_id != m_player.id() ? find_remote(event->attacker_id) : nullptr;
						game::entity* attacker =
							event->attacker_id == m_player.id()
								? &m_player
								: (attacker_remote != nullptr ? attacker_remote->sim.get() : nullptr);
						remote_entity* target_remote =
							event->target_id != m_player.id() ? find_remote(event->target_id) : nullptr;
						game::entity* target =
							event->target_id == m_player.id()
								? &m_player
								: (target_remote != nullptr ? target_remote->sim.get() : nullptr);

						// Play a remote attacker's swing, faced at its target; the local player's was predicted on the
						// click.
						if (attacker != nullptr && event->attacker_id != m_player.id())
						{
							if (target != nullptr)
							{
								const game::direction face = game::direction_from_delta(
									target->tile_x() - attacker->tile_x(), target->tile_y() - attacker->tile_y());
								attacker->set_direction(static_cast<std::uint8_t>(face));
							}
							if (attacker_remote != nullptr && attacker_remote->is_creature)
							{
								attacker->start_action(static_cast<std::uint8_t>(game::creature_action::attack));
							}
							else
							{
								// The pose comes from the event's stance, not from whether the blow landed.
								const bool combat_swing = event->stance == stance_combat;
								if (attacker_remote != nullptr && !attacker_remote->is_creature)
								{
									// and it is authoritative for the attacker's stance, so the pose they SETTLE
									// into after the swing matches the one they swung in
									auto& as_player = static_cast<game::player&>(*attacker);
									if (as_player.is_combat_stance() != combat_swing)
									{
										as_player.set_combat_stance(combat_swing);
									}
								}
								attacker->start_action(static_cast<std::uint8_t>(
									combat_swing ? game::entity_action::attack_combat
									             : game::entity_action::attack_peace));
							}
						}

						// the swing, the impact and the victim's voice - all bound in data, all positional so
						// the mixer pans them against the camera-centre listener
						play_attack_sounds(*event, attacker, target, attacker_remote, target_remote);
						// HB-0354: a surviving blow with damage staggers us on the server from now, ahead of the impact
						if (event->target_id == m_player.id() && event->damage > 0 && event->killed == 0)
						{
							note_local_stagger();
						}

						// The damage number appears at the strike's impact, and only when the local player dealt or
						// took it; the impact is still queued for others, since the same queue plays the flinch.
						const double swing_duration =
							attacker != nullptr ? attacker->action_duration(attacker->action()) : 0.0;
						if (event->hit == hb::shared::net::attack_hit_landed && event->damage > 0 && target != nullptr)
						{
							const bool local_is_involved = event->attacker_id == m_player.id() ||
							                               event->target_id == m_player.id();
							m_pending_impacts.push_back({event->target_id, event->damage,
							                             attack_impact_fraction * swing_duration,
							                             local_is_involved});
						}
						else if (event->hit == hb::shared::net::attack_hit_evaded && target != nullptr)
						{
							// The word lands where the blow would have; no flinch and no impact or pain sound.
							pending_impact impact;
							impact.target_id = event->target_id;
							impact.remaining_seconds = attack_impact_fraction * swing_duration;
							mark_evaded(impact, evade_source::melee);
							m_pending_impacts.push_back(impact);
						}

						// Killed: the target plays and holds its dying pose; the local player's death opens the revive
						// flow.
						if (event->killed != 0 && target != nullptr)
						{
							if (event->target_id == m_player.id())
							{
								mark_local_player_dead();
								play_sound_at(m_player, sound_bindings::character(
									sound_bindings::character_sound::dying, m_player.look().sex));
							}
							else if (target_remote != nullptr)
							{
								target_remote->dead = true;
								target->start_action(target_remote->is_creature
								                         ? static_cast<std::uint8_t>(game::creature_action::dying)
								                         : static_cast<std::uint8_t>(game::entity_action::dying));
								// the death cry: a creature's own, or the player voice for its sex
								if (target_remote->is_creature)
								{
									play_creature_sound(*target_remote, sound_bindings::creature_sound::dying);
								}
								else
								{
									play_sound_at(*target, sound_bindings::character(
										sound_bindings::character_sound::dying, target->look().sex));
								}
							}
						}
#ifdef DEF_CLAUDE_TESTING
						journal_attack_event(*event);
#endif
					}
				}
				// --- spells (protocol.h 0x00BB-0x00BF; spell_learned is handled above, in any phase) --------
				else if (id == hb::shared::net::message_id::spell_cast_begin)
				{
					if (const auto begin = hb::shared::net::spell_cast_begin::deserialize(incoming))
					{
						handle_spell_cast_begin(*begin);
					}
				}
				else if (id == hb::shared::net::message_id::spell_cast_cancelled)
				{
					if (const auto cancelled = hb::shared::net::spell_cast_cancelled::deserialize(incoming))
					{
						handle_spell_cast_cancelled(*cancelled);
					}
				}
				else if (id == hb::shared::net::message_id::spell_cast_resolved)
				{
					if (const auto resolved = hb::shared::net::spell_cast_resolved::deserialize(incoming))
					{
						handle_spell_cast_resolved(*resolved);
					}
				}
				else if (id == hb::shared::net::message_id::spell_hit)
				{
					if (const auto hit = hb::shared::net::spell_hit::deserialize(incoming))
					{
						handle_spell_hit(*hit);
					}
				}
				else if (id == hb::shared::net::message_id::entity_status_effects)
				{
					if (const auto statuses = hb::shared::net::entity_status_effects::deserialize(incoming))
					{
						handle_status_effects(*statuses);
					}
				}
				else if (id == hb::shared::net::message_id::entity_hp)
				{
					// A vitals push: the local player's drives the HUD; a remote's is only recorded (1999 drew no bar).
					if (const auto hp = hb::shared::net::entity_hp::deserialize(incoming))
					{
						if (hp->object_id != m_player.id())
						{
							const auto found = m_remote_entities.find(hp->object_id);
							if (found != m_remote_entities.end())
							{
								found->second.hp = hp->hp;
								found->second.max_hp = hp->max_hp;
#ifdef DEF_CLAUDE_TESTING
								journal_entity_hp(hp->object_id, hp->hp, hp->max_hp);
#endif
							}
						}
						else
						{
							const int prev_hp = m_vitals.hp;
							m_vitals.hp = hp->hp;
							m_vitals.max_hp = hp->max_hp;
							// An HP gain floats a green "+N" at the pool anchor: the local player's only heal readout
							// (user, 2026-09-06). prev > 0 skips a respawn.
							if (hp->hp > prev_hp && prev_hp > 0)
							{
								const world_point foot = entity_render_center(m_player, 0.0, tile_pixels);
								spawn_damage_number(m_player.id(), hp->hp - prev_hp, foot.x, foot.y, true);
							}
							// defensive: an hp update that drops us to 0 also opens the revive flow (the killing
							// attack_event is the usual trigger; this covers a death that arrives without one).
							if (hp->hp <= 0)
							{
								mark_local_player_dead();
							}
						}
					}
				}
				else if (id == hb::shared::net::message_id::vitals_update)
				{
					// the player's stamina + hunger changed (running spends SP; eating restores hunger). No other
					// message carries these incrementally, so mirror them here and let the HUD bars ease over.
					if (const auto v = hb::shared::net::vitals_update::deserialize(incoming))
					{
						m_vitals.mp = v->mp;
						m_vitals.max_mp = v->max_mp;
						m_vitals.sp = v->sp;
						m_vitals.max_sp = v->max_sp;
						m_vitals.hunger = v->hunger;
						m_vitals.max_hunger = v->max_hunger;
					}
				}
				else if (id == hb::shared::net::message_id::entity_experience)
				{
					// Level/experience changed; a level-up carries the recomputed, full-healed pools.
					if (const auto xp = hb::shared::net::entity_experience::deserialize(incoming))
					{
						if (xp->object_id == m_player.id())
						{
							const int new_level = static_cast<int>(xp->level);
							if (m_vitals.level > 0 && new_level > m_vitals.level)
							{
								// the local player gained a level: play the one-shot level-up burst at their feet
								const double px = m_player.tile_x() * tile_pixels + tile_pixels / 2.0;
								const double py = m_player.tile_y() * tile_pixels + tile_pixels / 2.0;
								m_effects.spawn_once("player_levelup", px, py, m_context.target, m_context.archives);
								// the level-up sting, plus the character's own cheer (the original layered both)
								m_context.audio.play(sound_bindings::event("stat_gain"));
								play_sound_at(m_player, sound_bindings::character(
									sound_bindings::character_sound::cheer, m_player.look().sex));
							}
							m_vitals.level = new_level;
							m_vitals.experience = xp->experience;
							m_vitals.experience_next = xp->experience_next;
							m_vitals.hp = xp->hp;
							m_vitals.max_hp = xp->max_hp;
							m_vitals.mp = xp->mp;
							m_vitals.max_mp = xp->max_mp;
							m_vitals.sp = xp->sp;
							m_vitals.max_sp = xp->max_sp;
						}
					}
				}
				else if (id == hb::shared::net::message_id::stats_updated)
				{
					// Authoritative progression state after a level-up or allocate attempt: adopt it wholesale.
					if (const auto update = hb::shared::net::stats_updated::deserialize(incoming))
					{
						bool attributes_moved = false;
						for (std::size_t i = 0; i < m_stats.attributes.size(); ++i)
						{
							const int value = static_cast<int>(update->stats[i]);
							attributes_moved = attributes_moved || m_stats.attributes[i] != value;
							m_stats.attributes[i] = value;
						}
						// Book tooltips quote stat-scaled ranges (spells.md 4.74): rebuild only on a real change.
						if (attributes_moved)
						{
							m_spell_book_dirty = true;
						}
						m_stats.unspent_points = static_cast<int>(update->unspent_stat_points);
						m_vitals.hp = update->hp;
						m_vitals.max_hp = update->max_hp;
						m_vitals.mp = update->mp;
						m_vitals.max_mp = update->max_mp;
						m_vitals.sp = update->sp;
						m_vitals.max_sp = update->max_sp;
					}
				}
				else if (id == hb::shared::net::message_id::object_appeared)
				{
					// a static map object entered our interest area (server-streamed); store it for drawing
					if (const auto appeared = hb::shared::net::object_appeared::deserialize(incoming))
					{
						// a re-sent id replaces the old placement, so its old footprint goes first
						map_object& object = m_map_objects[appeared->object_id];
						unblock_object_tiles(appeared->object_id, object);
						object = map_object{appeared->display_id, appeared->x, appeared->y, appeared->gameobject_id, {}};
						block_object_tiles(appeared->object_id, object);
#ifdef DEF_CLAUDE_TESTING
						frame_timing::get().note(frame_mark::objects_appeared);
#endif
					}
				}
				else if (id == hb::shared::net::message_id::object_vanished)
				{
					if (const auto vanished = hb::shared::net::object_vanished::deserialize(incoming))
					{
						if (const auto found = m_map_objects.find(vanished->object_id); found != m_map_objects.end())
						{
							unblock_object_tiles(found->first, found->second);
							m_map_objects.erase(found);
						}
						// an object out of view takes its window and any walk toward it with it
						if (vanished->object_id == m_object_window_id)
						{
							close_object_window_locally("object_vanished");
						}
						if (vanished->object_id == m_pending_object_use_id)
						{
							set_pending_object_use(0, pending_use_object_vanished);
						}
					}
				}
				else if (id == hb::shared::net::message_id::object_dialog_open)
				{
					if (const auto open = hb::shared::net::object_dialog_open::deserialize(incoming))
					{
						handle_object_dialog_open(*open);
					}
				}
				else if (id == hb::shared::net::message_id::object_dialog_end)
				{
					if (const auto end = hb::shared::net::object_dialog_end::deserialize(incoming))
					{
						handle_object_dialog_end(*end);
					}
				}
				else if (id == hb::shared::net::message_id::world_clock)
				{
					// The server's clock is a periodic correction; update() walks t every frame.
					if (const auto clock = hb::shared::net::world_clock::deserialize(incoming))
					{
						apply_world_clock(clock->time_scaled, clock->day_seconds, clock->night_seconds);
					}
				}
				else if (id == hb::shared::net::message_id::map_weather)
				{
					// A map's sky levels, cached per map name since the push can precede the switch; applied now if
					// current.
					if (const auto weather = hb::shared::net::map_weather::deserialize(incoming))
					{
						m_pending_weather_by_map[weather->map_name] = {weather->clouds, weather->weather};
						const bool current_map = weather->map_name == m_map_name;
						if (current_map)
						{
							m_sky_clouds01 = weather->clouds / weather_level_max;
							m_sky_weather01 = weather->weather / weather_level_max;
						}
#ifdef DEF_CLAUDE_TESTING
						// the levels the push carries, and whether they took effect here (a push can race a warp)
						journal_record(journal_channel::state_map, "weather_changed", [&](journal_fields& fields)
						{
							fields.add("map", weather->map_name)
								.add("clouds", weather->clouds)
								.add("weather", weather->weather)
								.add("clouds01", m_sky_clouds01)
								.add("weather01", m_sky_weather01)
								.add("applied", current_map);
						});
#endif
					}
				}
				else if (id == hb::shared::net::message_id::ground_item_appeared)
				{
					// an item lying on the ground entered our interest area: track it (the renderer draws the top
					// of each tile's stack; begin_pickup grabs the top)
					if (const auto appeared = hb::shared::net::ground_item_appeared::deserialize(incoming))
					{
						ground_item gi;
						const hb::shared::net::item_cache_row* def = m_context.content.item_of(static_cast<std::uint16_t>(appeared->item_id)); // display_id + name are definitional (items cache)
						gi.display_id = def != nullptr ? def->display_id : 0;
						gi.tile_x = appeared->x;
						gi.tile_y = appeared->y;
						gi.z = appeared->z;
						gi.item_id = appeared->item_id;
						gi.owner_id = appeared->owner_id;
						gi.owner_protect_until = appeared->owner_protect_until;
						gi.quantity = appeared->quantity;
						gi.item_name = def != nullptr ? def->item_name : std::string{};
						m_ground_items[appeared->ground_instance_id] = std::move(gi);
					}
				}
				else if (id == hb::shared::net::message_id::ground_item_vanished)
				{
					if (const auto vanished = hb::shared::net::ground_item_vanished::deserialize(incoming))
					{
						m_ground_items.erase(vanished->ground_instance_id);
					}
				}
				else if (id == hb::shared::net::message_id::ground_field_appeared)
				{
					// one burning cell of a persistent hazard - placed just now, or streamed in already alight
					if (const auto appeared = hb::shared::net::ground_field_appeared::deserialize(incoming))
					{
						handle_ground_field_appeared(*appeared);
					}
				}
				else if (id == hb::shared::net::message_id::ground_field_vanished)
				{
					if (const auto vanished = hb::shared::net::ground_field_vanished::deserialize(incoming))
					{
						handle_ground_field_vanished(*vanished);
					}
				}
				else if (id == hb::shared::net::message_id::action_notice)
				{
					// a brief reason an action was rejected (drop onto a full tile, full bag, not-your-loot, ...)
					if (const auto notice = hb::shared::net::action_notice::deserialize(incoming))
					{
						const auto code = static_cast<hb::shared::net::notice_code>(notice->code);
						apply_cast_notice(code);
						show_notice(code);
#ifdef DEF_CLAUDE_TESTING
						// an object request answered with a refusal (range, level, faction, item, cooldown)
						if (m_object_request_in_flight != 0)
						{
							journal_object_use("object_use_refused", m_object_request_in_flight,
							                   std::to_string(notice->code));
							m_object_request_in_flight = 0;
						}
#endif
					}
				}
				else if (id == hb::shared::net::message_id::resurrect_offer)
				{
					// someone cast Resurrection on our corpse: the question goes on OUR screen and nobody
					// else's, and the answer is ours (spells.md 4.50 item 8)
					if (const auto offer = hb::shared::net::resurrect_offer::deserialize(incoming))
					{
						handle_resurrect_offer(*offer);
					}
				}
				else if (id == hb::shared::net::message_id::spell_scan_result)
				{
					// the Scan answer, to the CASTER alone: a snapshot of the target's pools, composed here
					// from a lang.json template because the values ride and the sentence does not (4.60)
					if (const auto result = hb::shared::net::spell_scan_result::deserialize(incoming))
					{
						handle_spell_scan_result(*result);
					}
				}
				else if (id == hb::shared::net::message_id::world_warp)
				{
					// the server teleported us to another map: play the fade transition (the map switch
					// happens at full black, mid-fade), rather than snapping instantly
					if (const auto warp = hb::shared::net::world_warp::deserialize(incoming))
					{
						begin_warp(*warp);
					}
				}
				else if (id == hb::shared::net::message_id::teleport_tile_appeared)
				{
					// a teleport tile entered our interest area (server-authoritative; we only mark it)
					if (const auto appeared = hb::shared::net::teleport_tile_appeared::deserialize(incoming))
					{
						m_teleport_tiles.insert(pack_tile(appeared->x, appeared->y));
						m_teleport_smoke.invalidate();
					}
				}
				else if (id == hb::shared::net::message_id::teleport_tile_vanished)
				{
					if (const auto vanished = hb::shared::net::teleport_tile_vanished::deserialize(incoming))
					{
						m_teleport_tiles.erase(pack_tile(vanished->x, vanished->y));
						m_teleport_smoke.invalidate();
					}
				}
				else if (id == hb::shared::net::message_id::server_time_response)
				{
					// world-server clock + latency: store the server time + when we synced (the System tab
					// extrapolates a live value); if the token matches our last probe, record the round-trip.
					if (const auto reply = hb::shared::net::server_time_response::deserialize(incoming))
					{
						// both stamps come off the network thread; a reply it did not time falls back to now
						const auto timing = m_connection.probe_timing_of(reply->client_token);
						const auto reply_at = timing.has_value() ? timing->read_at : std::chrono::steady_clock::now();
						m_context.session.has_server_time = true;
						m_context.session.server_unix_seconds = reply->unix_seconds;
						m_context.session.server_synced_at = reply_at;
						if (reply->client_token == m_server_time_token && timing.has_value())
						{
							m_context.session.has_server_ping = true;
							m_context.session.server_ping_ms =
								std::chrono::duration<double, std::milli>(timing->read_at - timing->written_at).count();
#ifdef DEF_CLAUDE_TESTING
							// how the probe's life splits: game-thread queue -> wire, the wire round trip, and
							// wire -> this frame's drain (the part the ping no longer includes)
							const auto micros = [](std::chrono::steady_clock::duration span)
							{ return std::chrono::duration_cast<std::chrono::microseconds>(span).count(); };
							journal_record(journal_channel::net_packet, "latency_probe", [&](journal_fields& fields)
							{
								fields.add("round_trip_us", micros(timing->read_at - timing->written_at))
									.add("queue_to_write_us", micros(timing->written_at - m_server_time_sent_at))
									.add("read_to_drain_us", micros(std::chrono::steady_clock::now() - timing->read_at));
							});
#endif
						}
					}
				}
				else if (id == hb::shared::net::message_id::inventory_update)
				{
					// The full owned-item snapshot: rebuild the bag view wholesale.
					if (const auto update = hb::shared::net::inventory_update::deserialize(incoming))
					{
						m_owned_items.clear();
						m_equipped_items.clear();
						m_inventory_received = true;
						for (const auto& owned : update->items)
						{
							// The wire carries per-instance state; the definition resolves from the items cache (raw
							// name kept).
							const hb::shared::net::item_cache_row* def =
								m_context.content.item_of(static_cast<std::uint16_t>(owned.item_id));
							panel_item entry;
							entry.guid = owned.guid;
							entry.item_id = static_cast<int>(owned.item_id);
							entry.location = owned.location;
							entry.pos_x = owned.pos_x;
							entry.pos_y = owned.pos_y;
							entry.pos_z = owned.pos_z;
							entry.quantity = static_cast<int>(owned.quantity);
							// per-instance wear rides the wire (.claude/design/plans/completed/shop-dialog.md): 0 of a positive max =
							// broken (red icon, equip/use blocked, repairable at a blacksmith)
							entry.current_durability = static_cast<int>(owned.current_durability);
							entry.max_durability = static_cast<int>(owned.max_durability);
							if (def != nullptr)
							{
								apply_item_definition(entry, *def);
							}
							else
							{
								// Cache miss: a placeholder icon rather than a crash.
								hb::log::warning("inventory: item_id {} not in the items cache (placeholder)",
								                 owned.item_id);
							}
							// the description is resolved from loc_item at render (no interim wire placeholder now
							// that the loc cache is delivered); leave it empty as the fallback.
							entry.description.clear();
							if (owned.location == static_cast<std::uint8_t>(game::item_location::equipped))
							{
								m_equipped_items.push_back(std::move(entry));
							}
							else if (owned.location == static_cast<std::uint8_t>(game::item_location::inventory))
							{
								m_owned_items.push_back(std::move(entry));
							}
						}
						hb::log::info("inventory: received {} item(s) ({} in bag, {} equipped)",
						              update->items.size(), m_owned_items.size(), m_equipped_items.size());
						// gold and wear only ever change through a snapshot: refresh the shop wallet read-outs
						// and re-resolve the repair slot so an open shop tracks the new truth
						refresh_shop_wallet();
						if (auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop))
						{
							shop->refresh_repair_slot();
						}
						// a studying book colours its prices against this wallet: a learn's debit (sent BEFORE its
						// spell_learned) or any other gold move re-judges every unknown row on the next update
						if (m_spell_shop_npc_guid != 0)
						{
							m_spell_book_dirty = true;
						}
					}
				}
				else if (id == hb::shared::net::message_id::npc_interact_open)
				{
					// an NPC interaction opened: the server rolled the greeting; everything displayable
					// resolves from the dialogue cache by id (.claude/design/decisions/npc-dialogue.md)
					if (const auto open = hb::shared::net::npc_interact_open::deserialize(incoming))
					{
						hb::log::info("npc talk: opened with npc {} (greeting {})", open->npc_guid,
						              open->greeting_id);
						// the bar needs the creature TEMPLATE id (its cache key) - read it off the streamed remote
						if (const auto remote = m_remote_entities.find(open->npc_guid);
						    remote != m_remote_entities.end())
						{
							m_npc_bar.open_menu(open->npc_guid, remote->second.creature_id, open->greeting_id);
						}
					}
				}
				else if (id == hb::shared::net::message_id::npc_talk_state)
				{
					// the conversation moved to a talk node (tree entry or a branch)
					if (const auto state = hb::shared::net::npc_talk_state::deserialize(incoming))
					{
						hb::log::info("npc talk: npc {} at node {}", state->npc_guid, state->node_id);
						m_npc_bar.show_node(state->npc_guid, state->node_id);
					}
				}
				else if (id == hb::shared::net::message_id::npc_interact_end)
				{
					// the conversation is over (leave acknowledged, a close choice, or a server force-end)
					if (const auto end = hb::shared::net::npc_interact_end::deserialize(incoming))
					{
						hb::log::info("npc talk: ended with npc {}", end->npc_guid);
						if (m_npc_bar.active() && m_npc_bar.npc_guid() == end->npc_guid)
						{
							m_npc_bar.close();
						}
						// an open shop lives inside the interaction: ending it closes the window too
						if (m_shop_npc_guid == end->npc_guid)
						{
							m_shop_npc_guid = 0;
							m_shop_stock.clear();
							m_shop_sold.clear();
							m_dialogs.close(dialog_id::shop);
						}
						// ...and so does a study (magic-shop.md 5c.1): the book returns to what it was - a walk out of
						// range arrives here too, since the server answers it with npc_interact_end
						if (m_spell_shop_npc_guid == end->npc_guid)
						{
							end_spell_study(false);
						}
					}
				}
				else if (id == hb::shared::net::message_id::spell_shop_open)
				{
					// the picked Spell Shop offering was honoured: the player's own book opens STUDYING with the
					// teacher's list (.claude/design/plans/completed/magic-shop.md sect. 5c.1)
					if (const auto open = hb::shared::net::spell_shop_open::deserialize(incoming))
					{
						begin_spell_study(*open);
					}
				}
				else if (id == hb::shared::net::message_id::shop_open)
				{
					// the picked Shop offering was honoured: open the window with the shop's tabs, wares, and
					// the character's buy-back pool (.claude/design/plans/completed/shop-dialog.md, phase 3)
					if (const auto open = hb::shared::net::shop_open::deserialize(incoming))
					{
						// ONE SHOP AT A TIME INSIDE AN INTERACTION: the server closed a running study when it opened
						// this shop, so the book goes back to what it was before the study began
						end_spell_study(false);
						m_shop_npc_guid = open->npc_guid;
						m_shop_stock.assign(open->stock.begin(), open->stock.end());
						m_shop_sold.assign(open->sold.begin(), open->sold.end());
						// the window replaces the conversation bar (the bar's plate would cover the window's
						// bottom tab strip); closing the window leaves the keeper, like the bar's Leave
						if (m_npc_bar.active() && m_npc_bar.npc_guid() == open->npc_guid)
						{
							m_npc_bar.close();
						}
						if (!m_dialogs.is_open(dialog_id::shop))
						{
							m_dialogs.open(dialog_id::shop);
						}
						if (auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop))
						{
							shop->set_capabilities(open->can_buy != 0, open->can_sell != 0, open->can_repair != 0);
						}
						refresh_shop_lists();
						hb::log::info("shop: opened shop {} at npc {} ({} ware(s), {} buy-back row(s))",
						              open->shop_id, open->npc_guid, open->stock.size(), open->sold.size());
					}
				}
				else if (id == hb::shared::net::message_id::chat_message)
				{
					// a broadcast line, OUR OWN INCLUDED - the client never echoes locally, so this is the
					// single path every message renders through (.claude/design/plans/completed/chat_system.md)
					if (const auto line = hb::shared::net::chat_message::deserialize(incoming))
					{
						m_chat.receive(*line);
					}
				}
				else if (id == hb::shared::net::message_id::chat_rejected)
				{
					// The line we sent was refused, to us only (see chat_overlay::reject).
					if (const auto notice = hb::shared::net::chat_rejected::deserialize(incoming))
					{
						m_chat.reject(notice->reason);
					}
				}
				else if (id == hb::shared::net::message_id::shop_state)
				{
					// the buy-back pool changed (a sell / buy-back landed): adopt the new list; the item and
					// gold moves themselves arrive on the accompanying inventory_update
					if (const auto state = hb::shared::net::shop_state::deserialize(incoming))
					{
						if (m_shop_npc_guid == state->npc_guid)
						{
							m_shop_sold.assign(state->sold.begin(), state->sold.end());
							refresh_shop_lists();
						}
					}
				}
#ifdef DEF_CLAUDE_TESTING
				else if (id == hb::shared::net::message_id::creature_spawn_region)
				{
					// DEBUG: a creature spawn region for the tint overlay (home anchor + spawn rectangle)
					if (const auto region = hb::shared::net::creature_spawn_region::deserialize(incoming))
					{
						m_creature_spawns.push_back({region->anchor_x, region->anchor_y, region->rect_x,
						                             region->rect_y, region->rect_w, region->rect_h});
					}
				}
#endif
			}
		}
#ifdef DEF_CLAUDE_TESTING
		// ONE place catches every path that can move a stat (entry, entity_hp, vitals_update,
		// entity_experience, an accepted allocate) instead of four hand-maintained emission sites
		journal_stat_deltas();
#endif
		if (!alive && m_phase == phase::connecting)
		{
			hb::log::warning("world connection dropped before entry");
			mark_enter_failed("world.enter_failed_connect");
		}
		// A drop after entry (mid-warp included); mark_connection_lost moves the phase, so it fires once.
		else if (!alive && m_phase == phase::entered)
		{
			mark_connection_lost();
		}
	}

	void in_game_screen::render(renderer& target)
	{
#ifdef DEF_CLAUDE_TESTING
		[[maybe_unused]] const auto render_start = std::chrono::steady_clock::now();
#endif
		// real time since the last render, for the camera's framerate-independent eased follow. Clamped so
		// a stall (debugger break, window drag) does not fling the view across the map in one frame.
		const auto render_time = std::chrono::steady_clock::now();
		double frame_seconds = m_has_render_time
		                           ? std::chrono::duration<double>(render_time - m_last_render_time).count()
		                           : 0.0;
		frame_seconds = std::min(frame_seconds, 0.1);
		m_last_render_time = render_time;
		m_has_render_time = true;
		update_fps_counter(frame_seconds);

		// a drop keeps the last in-world view on screen, frozen, under the connection-lost notice
		const bool world_shown = m_phase == phase::entered || m_phase == phase::disconnected;
		target.clear(world_shown ? world_void_color : background_color);
		font& body = m_context.font_regular;

		if (world_shown)
		{
#ifdef DEF_CLAUDE_TESTING
			m_agent_world_frame_drawn = m_agent_world_frame_drawn || (m_phase == phase::entered && m_map_ready);
#endif
			[[maybe_unused]] std::size_t tiles_drawn = 0;
			// The map windows scroll with the glide, sampled at the same instant as the camera below.
			feed_map_windows_player(m_context.interpolation_alpha * simulation_step_seconds);

#ifdef DEF_CLAUDE_TESTING
			if (m_context.game.debug_overview)
			{
				// the whole map zoomed to fit - a perf stress view; the entity and grid are skipped
				tiles_drawn = draw_map_overview(target);
			}
			else
#endif
			{
#ifdef DEF_CLAUDE_TESTING
				// HB-0349: the in-world render split into consecutive sections for the frame-time recorder
				frame_lap lap;
#endif
				// Advance the eased camera follow at the interpolated instant.
				const double extra_seconds = m_context.interpolation_alpha * simulation_step_seconds;
				m_camera.update(extra_seconds, frame_seconds);

				// The world draws into an off-screen layer, composited at the camera's sub-pixel shift; the UI never
				// does.
				target.begin_world_layer(m_camera.view_width(), m_camera.view_height());
				target.clear(world_void_color);

				// layer order: ground tiles -> [object shadows] -> objects + characters.
				if (m_map_ready)
				{
					tiles_drawn = draw_map(target);
				}
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_map);
#endif
				// HB-0348: the teleport smoke's field and motes move on here; it draws once the occluder stamp exists
				if (m_map_ready)
				{
					update_teleport_smoke(target, frame_seconds);
				}
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_smoke);
				if (m_map_ready && m_context.game.debug_path)
				{
					draw_path_debug(target); // planned-path overlay sits on the ground, beneath objects
				}
				if (m_map_ready && m_context.game.debug_tints)
				{
					draw_tile_tints(target); // teleport/object/non-walkable tints, on the ground beneath objects
				}
#endif
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_map);
#endif
				// Rain splashes lie at tile level, under the sprites; streaks sort into the sprite pass.
				m_weather.set_view_origin(m_camera.to_world_x(0), m_camera.to_world_y(0));
				m_weather.draw_ground_splashes(target);
				// One depth-sorted pass for objects, entities and effects, over a shadow field laid first.
				// The light field is built here from values computed once and shared with the light layer.
				const double sky_keep = 1.0 - m_weather.ambient_gloom();
				const color sun_fill = m_light.sun_fill_color(sky_keep);
				const color moon_fill = m_light.moon_fill_color(sky_keep);
				const color focus_light = m_light.focus_light_color();
				const world_point focus_center = entity_render_center(m_player, extra_seconds, tile_pixels);
				// Every emitter is declared to the controller first; the field and the light layer both read that list.
				m_lights.begin_frame();
				m_lights.push({.shape = light_shape::fill, .tint = sun_fill});
				m_lights.push({.shape = light_shape::fill, .tint = moon_fill});
				// The player's focus light is artificial; its exemptions are declared by its flags.
				m_lights.push({.world_x = focus_center.x,
				               .world_y = focus_center.y,
				               .shape = light_shape::radial,
				               .radius = light_focus_radius,
				               .radius_y = light_focus_radius_y,
				               .tint = focus_light,
				               .produces_shadows = false,
				               .occludable = false,
				               .weather_dimmed = false,
				               .hard_edged = false});
				gather_object_lights();
				// The same interpolated instant the bugs are drawn at.
				gather_firefly_lights(extra_seconds);
				// HB-0348: each teleport mote's small pool on the ground beneath it
				if (m_map_ready)
				{
					m_teleport_smoke.gather_lights(m_lights, m_camera.origin_x(), m_camera.origin_y(),
					                               m_camera.view_width(), m_camera.view_height());
				}
				// A TREATED BODY'S OWN LIGHT - berserk shining through the night. Declared here with every other
				// emitter so the light layer below draws it like a lamp (see gather_status_lights).
				gather_status_lights(extra_seconds);
				// The weather's lightning strike authors its light (effects.md 10c, lighting-rework.md 1a).
				if (const auto flash = m_weather.current_flash_light(); flash.strength > 0.0)
				{
					const int strike_row = static_cast<int>(std::floor(flash.world_y / tile_pixels));
					const int strike_column = static_cast<int>(std::floor(flash.world_x / tile_pixels));
					const std::span<const world_point> channel = m_weather.strike_path();
					const double strike_height = strike_height_of(channel);
					// The wash: everything lifts, with real height so the flash throws shadows.
					light_emitter wash;
					wash.world_x = flash.world_x;
					wash.world_y = flash.world_y;
					wash.height = strike_height;
					wash.depth_tile_y = strike_row;
					wash.depth_tile_x = strike_column;
					wash.shape = light_shape::radial;
					wash.radius = flash.radius_x;
					wash.radius_y = flash.radius_y; // the strike authors its own ellipse; do not re-derive it
					wash.tint = lightning_strike_tint;
					wash.intensity = static_cast<float>(flash.strength * lightning_wash_gain);
					m_lights.push(wash);
					// The bolt itself: the path declared twice, wide and soft then narrow and fierce; no art needed.
					if (channel.size() >= 2)
					{
						light_emitter glow;
						glow.world_x = flash.world_x;
						glow.world_y = flash.world_y;
						// No height: nothing reads it for a channel emitter.
						glow.depth_tile_y = strike_row;
						glow.depth_tile_x = strike_column;
						glow.shape = light_shape::path;
						glow.radius = lightning_channel_glow_half_width;
						glow.tint = lightning_strike_tint;
						glow.intensity = static_cast<float>(flash.strength * lightning_channel_glow_gain);
						m_lights.set_path(glow, channel);
						m_lights.push(glow);
						// the core rides the SAME points - it is the same bolt seen at its centre, not a second
						// one, so any drift between the two would show as a glow with its bolt beside it
						light_emitter core = glow;
						core.radius = lightning_channel_core_half_width;
						core.intensity = static_cast<float>(flash.strength * lightning_channel_core_gain);
						m_lights.set_path(core, channel);
						m_lights.push(core);
					}
				}
				// Effect lights through the same contract (lighting-rework.md 1a). The lit tally feeds the perf overlay
				// and compiles out with it.
#ifdef DEF_CLAUDE_TESTING
				m_last_lit_effects = 0;
#endif
				for (std::size_t index = 0; index < m_effects.world_sprite_count(); ++index)
				{
					light_emitter emitter;
					if (m_effects.world_sprite_light(index, emitter))
					{
						m_lights.push(emitter);
#ifdef DEF_CLAUDE_TESTING
						++m_last_lit_effects;
#endif
					}
				}
				// the same for a live SPELL layer: spell_player owns its own instances, and its layers are
				// what a cast actually puts on screen
				for (std::size_t index = 0; index < m_spells.world_sprite_count(); ++index)
				{
					light_emitter emitter;
					if (m_spells.world_sprite_light(index, emitter))
					{
						// A bolt lights along its channel; set_path before push, since push copies.
						if (const std::span<const world_point> path = m_spells.world_sprite_path(index);
						    !path.empty())
						{
							m_lights.set_path(emitter, path);
						}
						m_lights.push(emitter);
#ifdef DEF_CLAUDE_TESTING
						++m_last_lit_effects;
#endif
					}
				}
				m_lights.finish();

				// The cloud deck's shadow offset: one projection at the view centre, computed once for both passes.
				const world_point deck_centre{m_camera.to_world_x(m_camera.view_width() / 2),
				                              m_camera.to_world_y(m_camera.view_height() / 2)};
				const shadow_projection deck = m_light.projection_at(deck_centre.x, deck_centre.y);
				const auto deck_offset_x =
					static_cast<float>(deck.x_per_height * weather_system::cloud_altitude_pixels());
				const auto deck_offset_y =
					static_cast<float>(deck.y_per_height * weather_system::cloud_altitude_pixels());

#ifdef DEF_CLAUDE_TESTING
				// The light field is a debug instrument only (its one reader is the "light at player" read-out).
				m_light_field.begin(m_camera.to_world_x(0), m_camera.to_world_y(0), m_camera.view_width(),
				                    m_camera.view_height());
				for (const light_emitter& emitter : m_lights.emitters())
				{
					// Intensity folds into the tint; both consumers read colour only.
					if (emitter.shape == light_shape::fill)
					{
						m_light_field.add_fill(scaled_tint(emitter.tint, pool_intensity(emitter)));
					}
					else if (emitter.shape == light_shape::path)
					{
						// A path has no centre; the vestigial field abstains (lighting-rework.md 1c).
						continue;
					}
					else
					{
						// The same two radial tiers the layer draws; it does not apply a cone's angular mask or the
						// overdrive passes, so the debug number is approximate for those.
						const ground_light lit = ground_light_for(emitter);
						m_light_field.add_radial(emitter.world_x, emitter.world_y, emitter.radius,
						                         emitter.radius_y, lit.field_lit, 0.0, pool_field_power);
						if (lit.has_beam)
						{
							m_light_field.add_radial(emitter.world_x, emitter.world_y,
							                         emitter.radius * pool_beam_fraction,
							                         emitter.radius_y * pool_beam_fraction, lit.beam_lit,
							                         beam_plateau_for_rung(lit.beam_rung), pool_beam_power);
						}
					}
				}
#endif
				// The depth-sorted list is built once and read by the sprites and the shadow field.
				build_draw_items(extra_seconds);
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_items);
#endif
				// HB-0341: the occluder stamp BEFORE anything reads it - the light stamp and the sprite pass both test
				// characters against it. Nothing large in view, or no backend support: characters draw as before.
				m_walk_behind_live = false;
				if (!m_walk_behind_occluders.empty() && target.walk_behind_available() && target.begin_occluder_stamp())
				{
					draw_world_occluders(target);
					target.end_occluder_stamp();
				}
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_occluders);
#endif
				// HB-0342: which art fades around the local player, and whether it is hidden at all, before any draw
				prepare_bubble(target, extra_seconds);
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_bubble);
				journal_walk_behind(extra_seconds);
#endif
				// Gate the depth stamp on the machine capability (depth_lit_available), not only the setting.
				const bool depth_lit_wanted = m_context.game.debug_depth_lit && target.depth_lit_available();
				// the depth OVERLAY draws the buffer itself, so it needs the pass run even on a backend where
				// no light could ever consume it - that is the whole point of being able to look at it.
				if (depth_lit_wanted || m_context.game.debug_depth_overlay)
				{
					// Depth first, gated on the begin: a failed begin leaves the world target bound, and stamping onto
					// it would bleed row colours around the sprites.
					if (target.begin_depth_stamp())
					{
						draw_world_depth(target, extra_seconds);
						target.end_depth_stamp();
					}
				}
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_depth);
#endif
				// HB-0348: the teleport haze, glow and mote blooms on the ground, beneath every object and character.
				// HB-0355: each large object then has the tiles on or in front of its anchor row drawn again over its
				// own art, straight after it in the sorted pass (draw_teleport_smoke_over).
				m_teleport_smoke_tested = m_walk_behind_live && target.ground_depth_available();
				if (m_map_ready)
				{
					m_teleport_smoke.draw_ground(target, m_camera.origin_x(), m_camera.origin_y(),
					                             m_camera.view_width(), m_camera.view_height());
				}
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_smoke);
#endif
				draw_world_sprites(target, extra_seconds);
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_sprites);
				journal_bubble();
#endif
				// The light field starts black; the sun and moon fills ADD to the old ambient (exact at noon and
				// midnight) and stay two draws so occlusion can mask them apart.
				target.begin_light_layer();
#ifdef DEF_CLAUDE_TESTING
				if (m_context.game.debug_legacy_ambient)
				{
					// The pre-inversion model: one flat fill over black is exactly the old clear.
					target.add_light_fill(m_light.legacy_ambient_color(sky_keep));
				}
				else
#endif
				{
					// the SAME two values the field took above, passed rather than recomputed
					target.add_light_fill(sun_fill);
					target.add_light_fill(moon_fill);
				}
				if (m_beam_ladder.empty())
				{
					// one bake per rung on the first night frame - the beam's plateau is per emitter and
					// cannot ride as a uniform without a fragment shader, so the curve is quantised
					m_soft_glow = make_glow(target, night_glow_texture_size, 0.0, pool_field_power);
					// the channel strip a PATH emitter rides: falloff across the width, flat along the length
					m_channel_glow = make_beam_glow(target, night_glow_texture_size);
					m_beam_ladder.reserve(beam_ladder_steps);
					for (int rung = 0; rung < beam_ladder_steps; ++rung)
					{
						m_beam_ladder.push_back(make_glow(target, night_glow_texture_size,
						                                  beam_plateau_for_rung(rung), pool_beam_power));
					}
				}
				// Cloud shadows land on the celestial fills only, so local lights draw after them at full strength;
				// either operator attenuates the sun and the moon together.
				m_weather.set_view_origin(m_camera.to_world_x(0), m_camera.to_world_y(0));
				// The A/B compares the operator only: occlude multiplies, off blends a shade with a colour floor.
				if (m_context.game.debug_cloud_occlusion)
				{
					target.begin_shadow_mask();
					m_weather.draw_cloud_shadows(target, weather_system::cloud_mode::occlude, deck_offset_x,
					                             deck_offset_y);
					target.end_shadow_mask();
				}
				else
				{
					m_weather.draw_cloud_shadows(target, weather_system::cloud_mode::tint, deck_offset_x,
					                             deck_offset_y);
				}
				// The sky's shadows land after the celestial fills and before local pools, via the mask scratch
				// so a caster is never darkened by its own shadow.
				target.begin_shadow_mask();
				draw_world_shadows(target, extra_seconds, celestial_shadow_source);
				target.end_shadow_mask();
				// The focus light goes after the clouds and outside the merge scratch, so nothing in the sky dims it.
				// Every radial emitter draws in one loop; the depth origin matches draw_world_depth's.
				const int depth_view_tile_y = this->depth_view_tile_y();
				{
					const rect glow_source{0, 0, night_glow_texture_size, night_glow_texture_size};
					const std::span<const light_emitter> pool_emitters = m_lights.emitters();
					for (std::size_t index = 0; index < pool_emitters.size(); ++index)
					{
						const light_emitter& emitter = pool_emitters[index];
						// A path lights along its line: one quad per segment, brightest on the axis.
						if (emitter.shape == light_shape::path)
						{
							// The spill share only; the excess over 1.0 is the over-expose tier's.
							draw_channel_light(target, emitter, std::min(pool_intensity(emitter), 1.0f));
							continue;
						}
						if (emitter.shape != light_shape::radial)
						{
							continue; // the fills went down above, before the clouds
						}
						const ground_light lit = ground_light_for(emitter);
						if ((lit.field_lit.r | lit.field_lit.g | lit.field_lit.b | lit.beam_lit.r
						     | lit.beam_lit.g | lit.beam_lit.b) == 0)
						{
							continue; // fully faded out - daytime for a lamp, or the focus light by day
						}
						// Both tiers draw on the pool's ellipse. A lamp that casts shadows draws through the merge
						// scratch so its shadows remove only its own light.
						const bool lamp_casts = has_shadow_casters(static_cast<int>(index));
						if (lamp_casts)
						{
							target.begin_light_merge();
						}
						// Depth-aware: a sprite in front of the light blocks it. Only occludable emitters, and
						// only where the backend can compare (depth_lit_wanted, asked once per frame).
						const bool depth_lit =
							depth_lit_wanted && emitter.occludable
							&& target.begin_depth_lit(depth_row_of(emitter, depth_view_tile_y),
							                          pool_depth_softness);
						// the pool breathes with the flame, smoothly - see pool_reach_scale
						const float reach = pool_reach_scale(emitter);
						const auto radius_x = static_cast<float>(emitter.radius) * reach;
						const auto radius_y = static_cast<float>(emitter.radius_y) * reach;
						const float glow_x = static_cast<float>(m_camera.to_screen_x(emitter.world_x));
						const float glow_y = static_cast<float>(m_camera.to_screen_y(emitter.world_y));
						// A coned fitting: the quad rotates in ground space before foreshortening; one mask per tier.
						const texture* field_cone = cone_glow_for(target, emitter, cone_field_bucket);
						// null for either reason a beam mask is not wanted: no beam tier, or no cone at all -
						// and in the second case field_cone is null too, so the disc path takes the emitter
						const texture* beam_cone =
							lit.has_beam ? cone_glow_for(target, emitter, lit.beam_rung) : nullptr;
						if (field_cone != nullptr)
						{
							const double facing = emitter.cone_facing_degrees * std::numbers::pi / half_circle_degrees;
							const double cos_f = std::cos(facing);
							const double sin_f = std::sin(facing);
							// The ground square takes the emitter's own radius_y / radius aspect, matching the disc
							// path.
							const double ground_aspect = emitter.radius > 0.0
							                                 ? emitter.radius_y / emitter.radius
							                                 : static_cast<double>(light_ground_iso_ratio);
							// One tier's quad: a ground-space square rotated to the facing, then flattened; the mask is
							// per tier.
							const auto draw_cone_tier = [&](const texture& mask, double half, int passes,
							                                const color& tint)
							{
								const std::array<double, quad_corner_count> corner_x{-half, half, half, -half};
								const std::array<double, quad_corner_count> corner_y{-half, -half, half, half};
								quad_corners xs{};
								quad_corners ys{};
								for (std::size_t c = 0; c < quad_corner_count; ++c)
								{
									const double rx = corner_x[c] * cos_f - corner_y[c] * sin_f;
									const double ry = corner_x[c] * sin_f + corner_y[c] * cos_f;
									xs[c] = static_cast<float>(glow_x + rx);
									ys[c] = static_cast<float>(glow_y + ry * ground_aspect);
								}
								for (int pass = 0; pass < passes; ++pass)
								{
									target.draw_quad_additive(mask, glow_source, xs, ys, tint);
								}
							};
							draw_cone_tier(*field_cone, radius_x, lit.field_passes, lit.field_lit);
							// the emitter is coned in here, so this pointer is null exactly when there is no
							// beam tier - the same question `lit.has_beam` asked before the mask was per tier
							if (beam_cone != nullptr)
							{
								// The beam tier takes the cone too, through its own rung's curve, so only the angle
								// changes.
								draw_cone_tier(*beam_cone, radius_x * pool_beam_fraction, lit.beam_passes,
								               lit.beam_lit);
							}
						}
						else
						{
							// Field first, then the beam over it; each tier spent as whole passes so bright light keeps
							// its colour.
							for (int pass = 0; pass < lit.field_passes; ++pass)
							{
								target.draw_tinted_scaled_additive(*m_soft_glow, glow_source, glow_x - radius_x,
								                                   glow_y - radius_y, radius_x * 2.0f,
								                                   radius_y * 2.0f, lit.field_lit);
							}
							if (lit.has_beam)
							{
								const auto beam_x = static_cast<float>(radius_x * pool_beam_fraction);
								const auto beam_y = static_cast<float>(radius_y * pool_beam_fraction);
								for (int pass = 0; pass < lit.beam_passes; ++pass)
								{
									target.draw_tinted_scaled_additive(*m_beam_ladder[lit.beam_rung], glow_source,
									                                   glow_x - beam_x, glow_y - beam_y,
									                                   beam_x * 2.0f, beam_y * 2.0f,
									                                   lit.beam_lit);
								}
							}
						}
						if (depth_lit)
						{
							// closed before the shadow mask: those draws are not this light's own pool and
							// must not be run through its depth compare
							target.end_depth_lit();
						}
						if (lamp_casts)
						{
							// the mask composites onto the SCRATCH (the target this scope opened over), so
							// what it removes is this pool and nothing else
							target.begin_shadow_mask();
							draw_world_shadows(target, extra_seconds, static_cast<int>(index));
							target.end_shadow_mask();
							target.end_light_merge();
						}
					}
				}
				// HB-0348: the teleport patch's own soft, moving glow, added into the light layer for the night.
				// HB-0355: the open ground takes it all; a large object only the light of the tiles on or in front of
				// its anchor row, over its own art.
				if (m_map_ready)
				{
					ground_depth open;
					const bool masked = teleport_ground_depth(target, ground_cover::open, open);
					m_teleport_smoke.draw_light_glow(target, m_camera.origin_x(), m_camera.origin_y(),
					                                 m_camera.view_width(), m_camera.view_height(),
					                                 masked ? &open : nullptr);
					if (masked)
					{
						for (const walk_behind_occluder& occluder : m_walk_behind_occluders)
						{
							draw_teleport_smoke_over(target, occluder, true);
						}
					}
				}
				// Per-pixel effect light: each lit effect's lightmap, plus its art additively so night can't dim it.
				// Only the lightmap is depth-compared (the art's blend may not be additive): a known residual.
				for (std::size_t index = 0; index < m_effects.world_sprite_count(); ++index)
				{
					double anchor_x = 0.0;
					double anchor_y = 0.0;
					m_effects.world_sprite_anchor(index, anchor_x, anchor_y);
					const bool depth_lit =
						depth_lit_wanted
						&& target.begin_depth_lit(
							static_cast<float>(depth_row_biased(anchor_y / tile_pixels, depth_view_tile_y)),
							pool_depth_softness);
					m_effects.draw_world_light(index, target, m_camera, effect_player::light_tier::spill);
					if (depth_lit)
					{
						target.end_depth_lit();
					}
					if (m_effects.world_sprite_emits_light(index))
					{
						m_effects.draw_world_sprite(index, target, m_camera);
					}
				}
				for (std::size_t index = 0; index < m_spells.world_sprite_count(); ++index)
				{
					double anchor_x = 0.0;
					double anchor_y = 0.0;
					m_spells.world_sprite_anchor(index, anchor_x, anchor_y);
					const bool depth_lit =
						depth_lit_wanted
						&& target.begin_depth_lit(
							static_cast<float>(depth_row_biased(anchor_y / tile_pixels, depth_view_tile_y)),
							pool_depth_softness);
					m_spells.draw_world_light(index, target, m_camera, effect_player::light_tier::spill);
					if (depth_lit)
					{
						target.end_depth_lit();
					}
					if (m_spells.world_sprite_emits_light(index))
					{
						m_spells.draw_world_sprite(index, target, m_camera);
					}
				}
				// Every contributor above is an emitter in the one field (lighting-rework.md 1a), drawn additively.
				// The screen and max blends are dormant, kept for the field's possible merge (spells.md 4.79).
				target.end_light_layer();
				// Static electricity over the lit frame, before the over-expose layer, so it reads with the toggle off.
				draw_status_statics(target, extra_seconds, depth_lit_wanted, depth_view_tile_y);
				// The over-expose layer: anything exceeding a pixel's painted colour, added once at the end. Its toggle
				// also removes the sun/moon shafts, the channel cores and the effect cores, not just the buffer.
				const bool overexpose = m_context.game.debug_overexpose;
				if (overexpose)
				{
					target.begin_overexpose_layer();
					// Sun and moon shafts first on the layer: light scattered in the air, over whatever it crosses.
					{
						// The direction is the cloud deck offset itself; the strength comes from the day curve with the
						// moon's share, and is zero under no sky (only a `cycle` map has one).
						const bool map_has_sky = m_map_light == map_environment::map_light::cycle;
						const double day = m_light.time_strength();
						const auto sky_strength =
							map_has_sky
								? static_cast<float>(day + (1.0 - day) * weather_system::moon_shaft_share())
								: 0.0f;
						m_weather.draw_light_shafts(target, deck_offset_x, deck_offset_y, sky_strength);
					}
					// Every lit effect's core: only what level x gain puts past 1.0, depth-compared on the spill's row.
					for (std::size_t index = 0; index < m_effects.world_sprite_count(); ++index)
					{
						double anchor_x = 0.0;
						double anchor_y = 0.0;
						m_effects.world_sprite_anchor(index, anchor_x, anchor_y);
						const bool depth_lit =
							depth_lit_wanted
							&& target.begin_depth_lit(
								static_cast<float>(depth_row_biased(anchor_y / tile_pixels, depth_view_tile_y)),
								pool_depth_softness);
						m_effects.draw_world_light(index, target, m_camera, effect_player::light_tier::core);
						if (depth_lit)
						{
							target.end_depth_lit();
						}
					}
					for (std::size_t index = 0; index < m_spells.world_sprite_count(); ++index)
					{
						double anchor_x = 0.0;
						double anchor_y = 0.0;
						m_spells.world_sprite_anchor(index, anchor_x, anchor_y);
						const bool depth_lit =
							depth_lit_wanted
							&& target.begin_depth_lit(
								static_cast<float>(depth_row_biased(anchor_y / tile_pixels, depth_view_tile_y)),
								pool_depth_softness);
						m_spells.draw_world_light(index, target, m_camera, effect_player::light_tier::core);
						if (depth_lit)
						{
							target.end_depth_lit();
						}
					}
					// Every channel's core: only what its intensity puts past 1.0.
					for (const light_emitter& emitter : m_lights.emitters())
					{
						if (emitter.shape == light_shape::path)
						{
							draw_channel_light(target, emitter, pool_intensity(emitter) - 1.0);
						}
					}
				}
				// The visible sources, over the composited world at the emitter's own height; soft glow for both tiers.
				if (m_soft_glow != nullptr)
				{
					const texture& core_glow = *m_soft_glow;
					const rect glow_source{0, 0, night_glow_texture_size, night_glow_texture_size};
					for (const light_emitter& emitter : m_lights.emitters())
					{
						if (!emitter.visible_source || emitter.intensity <= 0.0f)
						{
							continue;
						}
						// slide the tint toward white: a flame's centre reads hotter than its own colour,
						// and a purely tinted bloom looks like coloured paper rather than something burning
						const auto whiten = [](std::uint8_t channel)
						{
							return static_cast<std::uint8_t>(std::lround(
								channel + (channel_max_float - static_cast<float>(channel)) * source_core_whiten));
						};
						const float core_x = static_cast<float>(m_camera.to_screen_x(emitter.world_x));
						const float core_y =
							static_cast<float>(m_camera.to_screen_y(emitter.world_y - emitter.height));
						const color core_tint{whiten(emitter.tint.r), whiten(emitter.tint.g),
						                      whiten(emitter.tint.b), opaque_alpha};
						// The halo first, under the core; circular, since it glows in the air.
						const auto halo_alpha = static_cast<std::uint8_t>(std::clamp<std::int32_t>(
							std::lround(source_halo_alpha * emitter.intensity * emitter.flicker_scale), 0,
							channel_max));
						if (halo_alpha > 0)
						{
							// The halo radius and tint are authored per fitting, falling back to the built-ins.
							const float halo_radius =
								emitter.halo_radius > 0.0f ? emitter.halo_radius : source_halo_radius;
							const color halo_base =
								emitter.halo_tint.a > 0 ? emitter.halo_tint : emitter.tint;
							target.draw_tinted_scaled_additive(
								core_glow, glow_source, core_x - halo_radius, core_y - halo_radius,
								halo_radius * 2.0f, halo_radius * 2.0f,
								color{halo_base.r, halo_base.g, halo_base.b, halo_alpha});
						}
						// Whole additive passes plus the remainder: the centre blows white, the skirt stays tinted.
						// The core breathes with the flicker, as the pool does.
						double core_total =
							source_core_alpha * source_core_overdrive * emitter.intensity * emitter.flicker_scale;
						while (core_total > source_core_min_pass)
						{
							const auto pass = static_cast<std::uint8_t>(
								std::clamp<std::int32_t>(std::lround(core_total), 0, channel_max));
							target.draw_tinted_scaled_additive(
								core_glow, glow_source, core_x - source_core_radius,
								core_y - source_core_radius, source_core_radius * 2.0f,
								source_core_radius * 2.0f,
								color{core_tint.r, core_tint.g, core_tint.b, pass});
							core_total -= channel_max_double;
						}
					}
				}
				// HB-0348: the teleport motes, additively over the lit world so the night cannot dim them
				if (m_map_ready)
				{
					m_teleport_smoke.draw_motes(target, m_camera.origin_x(), m_camera.origin_y(),
					                            m_camera.view_width(), m_camera.view_height());
				}
				if (overexpose)
				{
					target.end_overexpose_layer();
				}
#ifdef DEF_CLAUDE_TESTING
				if (m_map_ready && m_context.game.debug_grid)
				{
					draw_tile_grid(target);
				}
				if (m_context.game.debug_light_overlay)
				{
					draw_light_overlay_world(target); // the ray toward the lamp + its ground marker, in-world
				}
				if (m_context.game.debug_depth_overlay)
				{
					target.debug_blit_depth(); // the stamp itself, over the world it describes
				}
#endif

#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_lights);
#endif
				target.end_world_layer(static_cast<float>(m_camera.subpixel_x()),
				                       static_cast<float>(m_camera.subpixel_y()));
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_composite);
#endif

				// combat-feedback overlay (creature names + floating damage numbers) on top of the composited
				// world, drawn crisp in the UI layer (positioned from the world view via the camera)
				draw_entity_overlays(target, extra_seconds);
				// Alt-revealed ground-item name labels, in the same crisp UI overlay layer
				draw_ground_item_labels(target);
				// Say bubbles draw in the world pass, so the chrome clips them (chat_system.md, draw order).
				m_say.render(target, [this, extra_seconds](std::uint32_t speaker_id, float& center_x,
				                                           float& foot_y)
				{ return say_anchor(speaker_id, extra_seconds, center_x, foot_y); },
				             world_text_scale());
#ifdef DEF_CLAUDE_TESTING
				if (m_context.game.debug_object_ids)
				{
					draw_object_id_labels(target); // per-object display ids, same crisp UI overlay layer
				}
				lap.split(frame_section::render_overlays);
#endif
			}
#ifdef DEF_CLAUDE_TESTING
			// the HUD's share: everything from here to the end of the in-world render
			frame_lap hud_lap;
#endif

#ifdef DEF_CLAUDE_TESTING
			// Draw cost is this render()'s time; the FPS moved to the user-facing counter.
			const auto frame_end = std::chrono::steady_clock::now();
			constexpr double smoothing = 0.1; // exponential moving average for the draw-cost readout
			const double render_seconds = std::chrono::duration<double>(frame_end - render_start).count();
			m_smoothed_render_seconds =
				m_smoothed_render_seconds == 0.0
					? render_seconds
					: m_smoothed_render_seconds + smoothing * (render_seconds - m_smoothed_render_seconds);
			m_last_tiles_drawn = tiles_drawn;
			if (m_context.game.debug_perf) // toggled from the Settings Debug tab (off by default)
			{
				draw_perf_overlay(target);
			}
			if (m_context.game.debug_light_overlay)
			{
				draw_light_overlay_readout(target); // the fixed light-state text block
			}
#endif
			draw_fps_counter(target); // user-facing FPS read-out (game_settings), independent of the debug overlay

			// a brief action-rejection notice (drop onto a full tile, full bag, not-your-loot, ...), centred
			// above the HUD; the wire code was mapped to a lang.json line in show_notice
			if (m_notice_seconds > 0.0 && !m_notice_text.empty())
			{
				font& notice_font = m_context.font_regular;
				constexpr color notice_shadow_color{0, 0, 0, 200};
				constexpr color notice_text_color{255, 210, 140, 255};
				const float width = static_cast<float>(notice_font.measure_text(m_notice_text));
				const float x = (static_cast<float>(target.ui_width()) - width) / 2.0f;
				notice_font.draw_text_scaled(target, m_notice_text, x + 1.0f, ground_notice_y + 1.0f, 1.0,
				                             notice_shadow_color);
				notice_font.draw_text_scaled(target, m_notice_text, x, ground_notice_y, 1.0,
				                             notice_text_color);
			}

			// Only the transient shadow-mode label draws here, centred on the window.
			const int ui_w = m_context.target.ui_width();
			// brief shadow-mode label after the 'o' toggle (a shipping feature - the visual feedback for the
			// mode switch); it holds, then fades over the last shadow_label_fade_seconds
			if (m_shadow_label_seconds > 0.0)
			{
				const std::string_view shadow_text = shadow_mode_label(m_context.graphics.shadow);
				const double fade = std::clamp(m_shadow_label_seconds / shadow_label_fade_seconds, 0.0, 1.0);
				const auto alpha = static_cast<std::uint8_t>(std::lround(fade * channel_max_double));
				const color text{title_color.r, title_color.g, title_color.b, alpha};
				const color shade{label_shadow.r, label_shadow.g, label_shadow.b, alpha};
				const int label_x = (ui_w - body.measure_text(shadow_text)) / 2;
				body.draw_text_shadowed(target, shadow_text, label_x, location_y + body.get_line_height(), text,
				                        shade);
			}

			// the minimap is now a draggable dialog (minimap_dialog) drawn with the other windows below.

			// The chat overlay sits above the world and below the chrome (chat_system.md draw order).
			m_chat.render(target);

			// Normal-tier windows render under the HUD; modals render over it afterwards.
			m_dialogs.render_under_hud(target, m_context);
			// an item being dragged between windows floats above the dialog stack but below the HUD (where the
			// inventory's own floating icon used to sit) - the broker draws it at the live UI scale on the cursor.
			m_dialogs.broker().render_overlay(target, m_context);

			// The HUD bar: background, portrait, eased vital fills, stance toggle, action grid and exp bar.
			// The status hover is cleared before the bar's guard, so a frame without a bar has none.
			m_status_icon_hover = -1;
			if (m_vitals.max_hp > 0)
			{
				sprite& hud = m_context.ui_widgets[ui_widgets::hud];
				// The HUD transform is frame-constant: computed once and threaded through every hud_scale_rect.
				const hud_transform t = hud_bg_transform();
				// The bar scales about its bottom-centre; blit() draws a HUD frame into its scaled rect.
				const auto blit = [&](std::size_t frame, int x, int y)
				{
					const auto piece = hud.get_frame(frame);
					hud.draw_scaled(target, frame,
					                hud_scale_rect(t, rect{x, y, piece.logical_width(), piece.logical_height()}));
				};
				blit(ui_widgets::hud_background, hud_x, hud_y);
				blit(ui_widgets::hud_portrait_frame, hud_x + hud_portrait_x, hud_y + hud_portrait_y);
				// the character's head portrait inside the ring (over the frame's dark disc, under the level badge)
				m_portrait.draw(target, m_context,
				                hud_scale_rect(t, rect{hud_x + hud_portrait_disc_cx - hud_portrait_disc_r,
				                                       hud_y + hud_portrait_disc_cy - hud_portrait_disc_r,
				                                       2 * hud_portrait_disc_r, 2 * hud_portrait_disc_r}),
				                m_player.look(), m_equipped_items); // worn set -> portrait reflects equipment live
				// the info panel: the 8-slice gold trim over the wooden middle, its open centre showing the wood
				const rect info_panel{
					hud_x + hud_status_x + hud_info_gap_after_bars, hud_y + hud_status_y + hud_info_margin_top,
					ui_widgets::hud_info_panel_width - hud_info_gap_after_bars - hud_info_gap_before_stance,
					ui_widgets::hud_info_panel_height - hud_info_margin_top - hud_info_margin_bottom};
				const rect info_on_screen = hud_scale_rect(t, info_panel);
				draw_eight_slice_scaled(target, hud, ui_widgets::hud_info_trim_frames,
				                        rect{info_on_screen.x, info_on_screen.y, info_panel.width, info_panel.height},
				                        t.scale_y);

				// HP / MP horizontal fills, clipped left-to-right to the eased fraction
				const auto draw_hbar = [&](std::size_t frame, int local_y, double frac)
				{
					// Round up so a sliver of health shows; safe because the ease snaps to its target.
					const int fw = static_cast<int>(std::ceil(std::clamp(frac, 0.0, 1.0) * hud_bar_h_w));
					if (fw <= 0)
					{
						return;
					}
					target.push_clip(hud_scale_rect(t, rect{hud_x + hud_hp_x, hud_y + local_y, fw, hud_bar_h_h}));
					blit(frame, hud_x + hud_hp_x, hud_y + local_y);
					target.pop_clip();
				};
				draw_hbar(ui_widgets::hud_health_fill, hud_hp_y, m_vital_fill[0]);
				draw_hbar(ui_widgets::hud_mana_fill, hud_mp_y, m_vital_fill[1]);

				// HP / MP value text: the true value, additive and right-aligned at the bar's far right.
				if (m_context.game.show_stat_values)
				{
					const auto draw_bar_value = [&](int local_y, int current, int maximum)
					{
						if (maximum <= 0)
						{
							return;
						}
						const std::string text = format_stat_value(current, maximum, m_context.game.stat_format);
						const rect anchor{hud_x + hud_hp_x, hud_y + local_y, hud_bar_h_w - bar_number_right_margin,
						                  hud_bar_h_h};
						draw_hud_number(target, t, anchor, hud_number_align::right, text, font_face::digits,
						                bar_number_px, bar_number_color, true);
					};
					draw_bar_value(hud_hp_y, m_vitals.hp, m_vitals.max_hp);
					draw_bar_value(hud_mp_y, m_vitals.mp, m_vitals.max_mp);
				}

				// stamina / hunger vertical fills, clipped bottom-to-top
				const auto draw_vbar = [&](std::size_t frame, int local_x, double frac)
				{
					const int fh = static_cast<int>(std::ceil(std::clamp(frac, 0.0, 1.0) * hud_bar_v_h));
					if (fh <= 0)
					{
						return;
					}
					target.push_clip(hud_scale_rect(
						t, rect{hud_x + local_x, hud_y + hud_bar_v_y + (hud_bar_v_h - fh), hud_bar_v_w, fh}));
					blit(frame, hud_x + local_x, hud_y + hud_bar_v_y);
					target.pop_clip();
				};
				draw_vbar(ui_widgets::hud_stamina_fill, hud_stamina_x, m_vital_fill[2]);
				draw_vbar(ui_widgets::hud_hunger_fill, hud_hunger_x, m_vital_fill[3]);

				// Hover is the cursor mapped back into unscaled HUD space (the stance toggle and the action grid).
				int hover_x = 0;
				int hover_y = 0;
				hud_local_point(m_context.mouse_x, m_context.mouse_y, hover_x, hover_y);

				// The stance toggle's three faces (user found the amber one, 2026-09-08): grey peace, gold combat +
				// safe attack, red combat unprotected. Peace hides the latch, which a cast still reads. The HD faces
				// scale into their square; the overlays SCREEN over it: the critical while Alt arms a critical
				// strike in combat stance (user ruling 2026-10-03), the highlight on hover.
				const std::size_t stance_frame =
					!m_player.is_combat_stance() ? ui_widgets::hud_stance_peace
					: m_context.game.safe_attack ? ui_widgets::hud_stance_safe
					                             : ui_widgets::hud_stance_combat;
				const rect stance_face = hud_scale_rect(
					t, rect{hud_x + hud_stance_face_x, hud_y + hud_stance_y, hud_stance_face_size, hud_stance_face_size});
				hud.draw_scaled(target, stance_frame, stance_face);
				if (m_player.is_combat_stance() && m_context.alt_down)
				{
					hud.draw_tinted_scaled_screen(target, ui_widgets::hud_stance_critical, stance_face, untinted_color);
				}
				if (hud_stance_rect().contains(hover_x, hover_y))
				{
					hud.draw_tinted_scaled_screen(target, ui_widgets::hud_stance_highlight, stance_face,
					                              ui_colors::stance_hover_screen_tint);
				}

				// action-button grid: each cell drawn from its own sliced frame; the hovered or pressed cell
				// swaps in its lit frame.
				const int hover_cell = hud_action_cell_at(hover_x, hover_y);
				const int lit_cell = m_hud_pressed_action >= 0 ? m_hud_pressed_action : hover_cell;
				for (int i = 0; i < hud_grid_cols * hud_grid_rows; ++i)
				{
					std::size_t frame = ui_widgets::hud_action_first + static_cast<std::size_t>(i);
					if (i == lit_cell)
					{
						const std::size_t base = m_hud_pressed_action >= 0 ? ui_widgets::hud_action_pressed_first
						                                                    : ui_widgets::hud_action_hover_first;
						frame = base + static_cast<std::size_t>(i);
					}
					// the slot maps to the screen first, so the fitted art is centred on whole on-screen pixels
					const rect slot = hud_scale_rect(t, hud_action_cell_rect(i));
					hud.draw_scaled(target, frame, fit_action_cell_art(slot, hud.get_frame(frame)));
				}
				// pulse the Character button while stat points are unspent (mirrors the sheet's Level-Up pulse), so
				// the player is nudged to spend them without a separate badge.
				if (m_stats.unspent_points > 0)
				{
					const rect cchar = hud_scale_rect(t, hud_action_cell_rect(hud_character_cell));
					constexpr double pulse_peak_alpha = 130.0;
					constexpr color pulse_tint{255, 232, 168, 255};
					const std::size_t char_frame =
						ui_widgets::hud_action_first + static_cast<std::size_t>(hud_character_cell);
					const auto glow = static_cast<std::uint8_t>(std::lround(pulse_peak_alpha * m_hud_pulse));
					// re-draw the button's OWN icon additively (not a flat rect) so the glow is exactly the button
					// shape + size at any HUD scale, matching the sheet's Level-Up pulse.
					hud.draw_tinted_scaled_additive(target, char_frame, fit_action_cell_art(cchar, hud.get_frame(char_frame)),
					                                color{pulse_tint.r, pulse_tint.g, pulse_tint.b, glow});
				}

				// Exp bar: only the fill clips to experience / experience_next; next == 0 is the cap, drawn full.
				const double exp_fraction = m_vitals.experience_next > 0
				    ? static_cast<double>(m_vitals.experience) / static_cast<double>(m_vitals.experience_next)
				    : 1.0;
				const int exp_left = hud_x + hud_exp_x;
				const int layer_y = hud_y + hud_exp_y + hud_exp_layer_dy;
				blit(ui_widgets::hud_exp_back, exp_left, hud_y + hud_exp_y);
				// rounds UP like the vital bars: the first point of experience earned toward a level should
				// show, rather than sitting invisible until it crosses a whole pixel of a 600px bar
				const int green_w = static_cast<int>(std::ceil(std::clamp(exp_fraction, 0.0, 1.0) * hud_exp_w));
				if (green_w > 0)
				{
					const int gh = static_cast<int>(hud.get_frame(ui_widgets::hud_exp_fill).logical_height());
					target.push_clip(hud_scale_rect(t, rect{exp_left, layer_y, green_w, gh}));
					blit(ui_widgets::hud_exp_fill, exp_left, layer_y);
					target.pop_clip();
				}
				blit(ui_widgets::hud_exp_gloss, exp_left, layer_y);

				// Exp value text, centred and additive, per the chosen format.
				if (m_context.game.show_exp_value)
				{
					const std::string text = format_exp_value(m_vitals.experience, m_vitals.experience_next,
					                                          m_context.game.exp_format);
					const int gh = static_cast<int>(hud.get_frame(ui_widgets::hud_exp_fill).logical_height());
					const rect anchor{exp_left, layer_y, hud_exp_w, gh}; // centre on the bar's midline
					draw_hud_number(target, t, anchor, hud_number_align::centred, text, font_face::digits,
					                bar_number_px, bar_number_color, true);
				}

				// The level badge over the portrait disc, drawn last; its number is additive.
				{
					blit(ui_widgets::hud_level_holder, hud_x + hud_level_x, hud_y + hud_level_y);
					const auto badge = hud.get_frame(ui_widgets::hud_level_holder);
					constexpr color level_number_color{235, 225, 200, 255}; // warm near-white glow under ADD blend
					const std::string text = std::format("{}", m_vitals.level);
					const rect anchor{hud_x + hud_level_x, hud_y + hud_level_y, badge.logical_width(),
					                  badge.logical_height()};
					draw_hud_number(target, t, anchor, hud_number_align::badge_centred, text, font_face::digits,
					                hud_level_number_px, level_number_color, true);
				}

				// The map name, centred in the info panel (the coordinates hang under the minimap, minimap_dialog).
				{
					constexpr color map_text_color{224, 214, 188, 255}; // warm parchment label over the wooden bar
					// non-additive: draw_hud_number lays its own 1px drop shadow under the flat label
					draw_hud_number(target, t, info_panel, hud_number_align::centred, localized_map_name(),
					                font_face::overlay_small, hud_map_line_px, map_text_color, false);
				}

				// The status icon row above the bar: positive left, negative right, laid out in HUD-local space.
				// Relaid out on change, and retried while a status's cache row is missing.
				{
					const bool cache_gap = m_status_icons.slots().empty() && !m_player_statuses.empty();
					if (m_status_icons_revision != m_player_statuses_revision || cache_gap)
					{
						// The receipt time, not now, so render lag is not baked into every countdown.
						m_status_icons.layout(hud_bar_rect(), m_player_statuses, m_player_statuses_received_at);
						m_status_icons_revision = m_player_statuses_revision;
					}
					m_status_icons.render(target, [this, &t](const rect& r) { return hud_scale_rect(t, r); });
					int sx = 0;
					int sy = 0;
					hud_local_point(m_context.mouse_x, m_context.mouse_y, sx, sy);
					m_status_icon_hover = m_status_icons.slot_at(sx, sy);
				}

				// Stamina / hunger hover tooltips, hit-tested in unscaled HUD space.
				{
					int lx = 0;
					int ly = 0;
					hud_local_point(m_context.mouse_x, m_context.mouse_y, lx, ly);
					const rect stamina_bar{hud_x + hud_stamina_x, hud_y + hud_bar_v_y, hud_bar_v_w, hud_bar_v_h};
					const rect hunger_bar{hud_x + hud_hunger_x, hud_y + hud_bar_v_y, hud_bar_v_w, hud_bar_v_h};
					std::string tip;
					if (stamina_bar.contains(lx, ly))
					{
						tip = std::vformat(std::string(lang::get("world.tooltip.stamina")),
						                   std::make_format_args(m_vitals.sp, m_vitals.max_sp));
					}
					else if (hunger_bar.contains(lx, ly))
					{
						const int pct =
							m_vitals.max_hunger > 0 ? m_vitals.hunger * percent_full / m_vitals.max_hunger : 0;
						tip = std::vformat(std::string(lang::get("world.tooltip.hunger")), std::make_format_args(pct));
					}
					if (!tip.empty())
					{
						font& f = m_context.font_regular;
						constexpr int pad = 4;
						constexpr int cursor_offset_x = 14; // right of the pointer's tip, clear of the sprite
						constexpr int cursor_gap_y = 4;
						constexpr color fill_color{18, 16, 14, 235};
						constexpr color text_color{235, 228, 210, 255};
						constexpr color text_shadow_color{0, 0, 0, 255};
						const int bw = f.measure_text(tip) + 2 * pad;
						const int bh = f.get_line_height() + 2 * pad;
						const int bx = std::clamp(m_context.mouse_x + cursor_offset_x, 0,
						                          std::max(0, m_context.target.ui_width() - bw));
						const int by = std::max(0, m_context.mouse_y - bh - cursor_gap_y);
						const rect box{bx, by, bw, bh};
						constexpr color border{120, 108, 86, 255};
						target.fill_rect(box, fill_color);
						target.fill_rect(rect{box.x, box.y, box.width, 1}, border);
						target.fill_rect(rect{box.x, box.y + box.height - 1, box.width, 1}, border);
						target.fill_rect(rect{box.x, box.y, 1, box.height}, border);
						target.fill_rect(rect{box.x + box.width - 1, box.y, 1, box.height}, border);
						f.draw_text_shadowed(target, tip, box.x + pad, box.y + pad, text_color, text_shadow_color);
					}
				}

			}

			// the NPC conversation bar rides just ABOVE the HUD action bar (non-modal: the world stays
			// visible behind it). Anchored to the SCALED bar top so it holds at any HUD scale and width.
			if (m_npc_bar.active())
			{
				constexpr int npc_bar_hud_gap = 6; // breathing room between the panel and the action bar
				const int hud_top = hud_scale_rect(hud_bar_rect()).y;
				m_npc_bar.render(target, hud_top - npc_bar_hud_gap);
			}

			// a window too tall for the space above the bar lifts the normal windows over it (HB-0286); an item
			// dragged between them floats above them again
			if (m_dialogs.windows_cover_bar(m_context))
			{
				m_dialogs.render_over_bar(target, m_context);
				m_dialogs.broker().render_overlay(target, m_context);
			}

			// modal dialogs (a confirm-revert) dim the screen and sit ON TOP of the HUD; the normal dialogs
			// and the inventory already rendered UNDER the HUD above
			m_dialogs.render_over_hud(target, m_context);
			// item tooltips draw LAST - after the HUD and modals - so a tooltip near the bottom of the screen sits
			// ABOVE the action bar instead of being painted over by it.
			m_dialogs.render_tooltip_overlay(target, m_context);
			// the status icon row's own tooltip, for the same reason and after the same modals: the row sits
			// against the bottom of the view, which is precisely where the bar would paint over it.
			m_status_icons.render_tooltip(target, m_status_icon_hover);

			// teleport fade: a black overlay over EVERYTHING (world, UI, minimap), drawn last. Alpha ramps
			// 0->1 fading out and 1->0 fading in, so the map switch at full black is hidden.
			if (m_warp_fade != warp_fade::none)
			{
				const double progress = (m_warp_fade == warp_fade::out)
				                            ? m_warp_fade_seconds / warp_fade_out_seconds
				                            : 1.0 - m_warp_fade_seconds / warp_fade_in_seconds;
				const auto alpha = static_cast<std::uint8_t>(std::clamp(progress, 0.0, 1.0) * channel_max_double);
				// the whole window, including any letterbox bars - not just the 640x480 logical view
				target.fill_output(color{0, 0, 0, alpha});
			}
#ifdef DEF_CLAUDE_TESTING
			hud_lap.split(frame_section::render_hud);
			// the one-off ready marker: the end of the frame that first drew the entered world (HB-0159)
			if (m_agent_world_frame_drawn && !m_agent_world_ready_recorded)
			{
				m_agent_world_ready_recorded = true;
				journal_record(journal_channel::ui_screen, "world_ready", [&](journal_fields& fields)
				{
					fields.add("map", m_map_name).add("tile_x", m_player.tile_x()).add("tile_y", m_player.tile_y());
				});
			}
#endif
			return;
		}

		// Connecting / failed: the entering popup over the dusk backdrop.
		m_dialogs.render_under_hud(target, m_context);
	}

#ifdef DEF_CLAUDE_TESTING
	// Streamed-entity journal records, so a two-client test can assert what each client saw.
	void in_game_screen::journal_entity_moved(std::uint32_t object_id, int x, int y, bool running)
	{
		journal_record(journal_channel::state_entity_motion, "entity_moved", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("x", x).add("y", y).add("running", running);
		});
	}

	void in_game_screen::journal_entity_stopped(std::uint32_t object_id, int x, int y)
	{
		journal_record(journal_channel::state_entity_motion, "entity_stopped", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("x", x).add("y", y);
		});
	}

	void in_game_screen::journal_entity_facing(std::uint32_t object_id, std::uint8_t direction, bool is_self)
	{
		journal_record(journal_channel::state_entity, "entity_facing_changed", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("direction", direction).add("self", is_self);
		});
	}

	void in_game_screen::journal_entity_hp(std::uint32_t object_id, int hp, int max_hp)
	{
		// remotes only - the local player's HP already reports through player_stat_changed on the state.player
		// channel, and emitting both would double a channel that regen alone keeps busy
		journal_record(journal_channel::state_entity, "entity_hp", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("hp", hp).add("max_hp", max_hp);
		});
	}

	void in_game_screen::journal_entity_left(std::uint32_t object_id, std::string_view reason)
	{
		journal_record(journal_channel::state_entity, "entity_left", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("reason", reason);
		});
	}

	void in_game_screen::journal_spell_cast_begin(const hb::shared::net::spell_cast_begin& begin)
	{
		journal_record(journal_channel::visual_effect, "spell_cast_begin", [&](journal_fields& fields)
		{
			fields.add("caster", begin.caster_id).add("spell", begin.spell_id).add("cast_ms", begin.cast_ms);
		});
	}

	void in_game_screen::journal_entity_equipment(std::uint32_t object_id, std::size_t worn_count)
	{
		journal_record(journal_channel::state_entity, "entity_equipment", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("worn", static_cast<int>(worn_count));
		});
	}

	void in_game_screen::journal_entity_status(const hb::shared::net::entity_status_changed& status, bool is_self)
	{
		journal_record(journal_channel::state_entity, "entity_status", [&](journal_fields& fields)
		{
			fields.add("object_id", status.object_id)
				.add("self", is_self)
				.add("faction", static_cast<int>(status.faction))
				.add("engagement", static_cast<int>(status.engagement))
				.add("criminal_count", status.criminal_count)
				.add("combat_stance", status.combat_stance != 0)
				.add("dead", status.dead != 0);
		});
	}

	void in_game_screen::journal_attack_event(const hb::shared::net::attack_event& event)
	{
		journal_record(journal_channel::state_entity, "attack_event", [&](journal_fields& fields)
		{
			fields.add("attacker_id", event.attacker_id)
				.add("target_id", event.target_id)
				.add("attack_type", static_cast<int>(event.attack_type))
				.add("stance", static_cast<int>(event.stance))
				.add("hit", event.hit == hb::shared::net::attack_hit_landed)
				.add("evaded", event.hit == hb::shared::net::attack_hit_evaded)
				.add("killed", event.killed != 0)
				.add("damage", static_cast<int>(event.damage));
		});
	}

	void in_game_screen::journal_attack_request(std::uint32_t target_id, std::uint8_t attack_type,
	                                            bool safe_attack)
	{
		// The safe_attack byte this swing put on the wire, with its two halves (latch, held Ctrl).
		journal_record(journal_channel::state_player, "attack_request_sent", [&](journal_fields& fields)
		{
			fields.add("target_id", static_cast<std::int64_t>(target_id))
				.add("attack_type", static_cast<int>(attack_type))
				.add("safe_attack", safe_attack)
				.add("safe_attack_toggle", m_context.game.safe_attack)
				.add("ctrl_down", m_context.ctrl_down);
		});
	}

	void in_game_screen::journal_stance_changed()
	{
		journal_record(journal_channel::state_player, "stance_changed", [this](journal_fields& fields)
		{
			const bool combat = m_player.is_combat_stance();
			fields.add("stance", combat ? "combat" : "peace").add("combat", combat);
		});
	}

	void in_game_screen::journal_stance_requested(bool combat)
	{
		journal_record(journal_channel::state_player, "stance_requested", [&](journal_fields& fields)
		{
			fields.add("stance", combat ? "combat" : "peace").add("combat", combat);
		});
	}

	void in_game_screen::journal_facing_requested(std::uint8_t direction)
	{
		journal_record(journal_channel::state_player, "facing_requested", [&](journal_fields& fields)
		{
			fields.add("direction", direction);
		});
	}

	void in_game_screen::journal_stat_deltas()
	{
		agent_journal& journal = agent_journal::get();
		if (!journal.enabled(journal_channel::state_player))
		{
			// the mirror deliberately stays where it was: switching the channel back on then reports every
			// stat that moved while it was off, as one delta each, rather than losing them
			return;
		}
		// the seven primary attributes, in the wire order the server streams them
		static constexpr std::array<std::string_view, hb::shared::net::character_stat_count> attribute_names{
			"str", "vit", "dex", "int", "mag", "spi", "agi"};
		const auto report = [](std::string_view stat, std::int64_t value, std::int64_t previous)
		{
			journal_record(journal_channel::state_player, "player_stat_changed", [&](journal_fields& fields)
			{
				fields.add("stat", stat).add("value", value).add("previous", previous);
			});
		};
		const auto compare_int = [&](std::string_view stat, int live, int& mirrored)
		{
			if (live != mirrored)
			{
				report(stat, live, mirrored);
				mirrored = live;
			}
		};
		compare_int("hp", m_vitals.hp, m_journal_vitals.hp);
		compare_int("max_hp", m_vitals.max_hp, m_journal_vitals.max_hp);
		compare_int("mp", m_vitals.mp, m_journal_vitals.mp);
		compare_int("max_mp", m_vitals.max_mp, m_journal_vitals.max_mp);
		compare_int("sp", m_vitals.sp, m_journal_vitals.sp);
		compare_int("max_sp", m_vitals.max_sp, m_journal_vitals.max_sp);
		compare_int("hunger", m_vitals.hunger, m_journal_vitals.hunger);
		compare_int("max_hunger", m_vitals.max_hunger, m_journal_vitals.max_hunger);
		compare_int("level", m_vitals.level, m_journal_vitals.level);
		compare_int("unspent_points", m_stats.unspent_points, m_journal_stats.unspent_points);
		if (m_vitals.experience != m_journal_vitals.experience)
		{
			report("experience", static_cast<std::int64_t>(m_vitals.experience),
			       static_cast<std::int64_t>(m_journal_vitals.experience));
			m_journal_vitals.experience = m_vitals.experience;
		}
		if (m_vitals.experience_next != m_journal_vitals.experience_next)
		{
			report("experience_next", static_cast<std::int64_t>(m_vitals.experience_next),
			       static_cast<std::int64_t>(m_journal_vitals.experience_next));
			m_journal_vitals.experience_next = m_vitals.experience_next;
		}
		for (std::size_t i = 0; i < attribute_names.size(); ++i)
		{
			compare_int(attribute_names[i], m_stats.attributes[i], m_journal_stats.attributes[i]);
		}
	}

	void in_game_screen::journal_cast_click_ignored(int screen_x, int screen_y, std::string_view reason)
	{
		// Self-explaining: spell, remaining and total wind-up, and the clicked point, in one row.
		const game::tile_coord tile = tile_at_screen(screen_x, screen_y);
		journal_record(journal_channel::client_warnings, "cast_click_ignored", [&](journal_fields& fields)
		{
			fields.add("spell", m_cast_spell_id)
				.add("reason", reason)
				.add("remaining_ms", static_cast<std::int64_t>(m_server_cast_seconds * units::milliseconds_per_second + 0.5))
				.add("x", screen_x)
				.add("y", screen_y)
				.add("tile_x", static_cast<int>(tile.x))
				.add("tile_y", static_cast<int>(tile.y));
		});
	}

	void in_game_screen::journal_cast_aim(std::uint32_t target_id, game::tile_coord aim,
	                                      game::tile_coord cursor_tile, bool on_self)
	{
		// Both tiles, since the body tile vs cursor tile fault is invisible from one; safe_attack as sent,
		// with ctrl_down beside it to prove Ctrl no longer reaches a cast.
		journal_record(journal_channel::visual_effect, "spell_release_sent", [&](journal_fields& fields)
		{
			fields.add("spell", m_cast_spell_id)
				.add("spell_row_id", static_cast<std::int64_t>(m_cast_spell_row_id))
				.add("target_id", static_cast<std::int64_t>(target_id))
				.add("on_self", on_self)
				.add("safe_attack", spell_safe_attack_armed())
				.add("safe_attack_toggle", m_context.game.safe_attack)
				.add("ctrl_down", m_context.ctrl_down)
				.add("tile_x", aim.x)
				.add("tile_y", aim.y)
				.add("cursor_tile_x", cursor_tile.x)
				.add("cursor_tile_y", cursor_tile.y);
		});
	}

	std::string in_game_screen::agent_probe(int logical_x, int logical_y)
	{
		nlohmann::json probe;
		probe["logical"] = {logical_x, logical_y};
		probe["player_tile"] = {static_cast<int>(m_player.tile_x()), static_cast<int>(m_player.tile_y())};
		if (!m_minimap.is_empty())
		{
			// The corner minimap's last drawn view, unrounded: it moves every frame of a step, not once per tile.
			const minimap::view_probe& view = m_minimap.corner_view_probe();
			probe["minimap_view"] = {{"origin_tile", {view.origin_tile_x, view.origin_tile_y}},
			                         {"origin_px", {view.origin_px_x, view.origin_px_y}},
			                         {"player_tile", {view.player_tile_x, view.player_tile_y}},
			                         {"level", view.level}};
		}
		probe["combat_stance"] = m_player.is_combat_stance();
		probe["player_dead"] = m_player_dead;
		// HB-0348: the haze fields (shader or plain), and the live and drawn motes
		probe["teleport_smoke"] = {{"enabled", m_teleport_smoke.enabled()},
		                           {"teleport_tiles", m_teleport_tiles.size()},
		                           {"field_tiles", m_teleport_smoke.tile_count()},
		                           {"fields", m_teleport_smoke.group_count()},
		                           {"fields_drawn", m_teleport_smoke.groups_drawn()},
		                           {"shader", m_teleport_smoke.shader_drawn()},
		                           {"motes", m_teleport_smoke.mote_count()},
		                           {"motes_drawn", m_teleport_smoke.motes_drawn()},
		                           {"blooms_drawn", m_teleport_smoke.blooms_drawn()},
		                           {"mote_lights", m_teleport_smoke.lights_declared()},
		                           {"glows_drawn", m_teleport_smoke.glows_drawn()},
		                           {"depth_tested", m_teleport_smoke_tested},
		                           {"repaints", m_teleport_smoke.repaints()}};
		// Safe attack mode as both gates read it: melee (latch minus held Ctrl) and spell (latch alone).
		// TRUE means protected (4.58).
		probe["safe_attack"] = melee_safe_attack_armed();
		probe["safe_attack_spell"] = spell_safe_attack_armed(); // the cast's value: the latch, Ctrl ignored
		probe["safe_attack_toggle"] = m_context.game.safe_attack;            // the sticky Ctrl+A mode on its own
		probe["ctrl_down"] = m_context.ctrl_down;               // hardware Ctrl or the bridge's modifier latch

		// The two Illusion states, neither answerable from a screenshot.
		probe["illusion_disguises_factions"] = illusion_disguises_factions();
		probe["illusion_inverts_movement"] = illusion_inverts_movement();
		// masks_identity: a disguised crowd looks like an ordinary one in a screenshot.
		probe["illusion_masks_identity"] = illusion_masks_identity();

		// HUD hit-test first: a click on the bottom bar is consumed before any world command (see handle_event),
		// so report whether this point lands on the bar and specifically on the stance toggle.
		int hud_px = 0;
		int hud_py = 0;
		hud_local_point(logical_x, logical_y, hud_px, hud_py);
		const bool on_hud = hud_bar_rect().contains(hud_px, hud_py);
		probe["on_hud"] = on_hud;
		// what a click here reaches first - a window, a modal, the bar, the minimap, the big map - else the world
		const agent_front front = agent_front_at(logical_x, logical_y);
		probe["front"] = {{"kind", front.kind}, {"owner", front.owner}};
		if (front.kind != front_kind::world)
		{
			probe["covered_by"] = front.owner;
		}
		if (on_hud)
		{
			probe["on_stance_button"] = hud_stance_rect().contains(hud_px, hud_py);
		}
		else
		{
			// the world tile the point resolves to (the same tile_at_screen a real click uses), plus any
			// attackable creature whose silhouette it lands on - so the harness can aim a move/attack exactly.
			const game::tile_coord tile = tile_at_screen(logical_x, logical_y);
			probe["world_tile"] = {static_cast<int>(tile.x), static_cast<int>(tile.y)};
			probe["world_tile_teleport"] = m_teleport_tiles.contains(pack_tile(tile.x, tile.y));
			// Where a ground click would send the player (mirrored under Illusion Movement).
			const game::tile_coord walk_to = illusion_mirror_goal(tile);
			probe["walk_goal_tile"] = {static_cast<int>(walk_to.x), static_cast<int>(walk_to.y)};
			// HB-0321: why the tile blocks - the map file's own bit versus a streamed object's footprint
			nlohmann::json blocking_objects = nlohmann::json::array();
			for (const auto& [object_id, object] : m_map_objects)
			{
				const bool covers = std::any_of(object.footprint.begin(), object.footprint.end(),
				                                [&](const game::footprint_offset& offset)
				                                {
					                                return object.tile_x + offset.dx == tile.x
					                                       && object.tile_y + offset.dy == tile.y;
				                                });
				if (covers)
				{
					blocking_objects.push_back(object_id);
				}
			}
			probe["tile_blocking"] = {
				{"map_blocked", m_map.in_bounds(tile.x, tile.y)
				                    && (m_map.attributes[m_map.index(tile.x, tile.y)] & game::map_flags::blocked) != 0},
				{"object_blocked", m_map.is_object_blocked(tile.x, tile.y)},
				{"object_count", game::object_block_count(m_map, tile.x, tile.y)},
				{"water", m_map.is_water(tile.x, tile.y)},
				{"passable", m_map.is_passable(tile.x, tile.y)},
				{"objects", std::move(blocking_objects)}};
			probe["walk_behind"] = nlohmann::json::parse(walk_behind_probe(logical_x, logical_y));
			probe["bubble"] = nlohmann::json::parse(bubble_probe());
			// The click-to-use object a click here would use (live entities still take the click first).
			if (const std::uint32_t object_id = object_at(logical_x, logical_y, object_pick_filter::interactive);
			    object_id != 0)
			{
				const map_object& object = m_map_objects.at(object_id);
				const hb::shared::net::gameobject_interaction_cache_row& row = *object_interaction(object_id);
				probe["object"] = {{"object_id", object_id},
				                   {"gameobject_id", object.gameobject_id},
				                   {"display_id", object.display_id},
				                   {"tile", {object.tile_x, object.tile_y}},
				                   {"use_range", row.use_range},
				                   {"action", row.action},
				                   {"action_kind", row.action_kind},
				                   {"cursor_frame", object_cursor_frame(row)}};
			}
			probe["object_window"] = m_object_window_id;
			probe["pending_object_use"] = m_pending_object_use_id;
			// The pick a real click resolves, with both verdicts reported separately.
			const cursor_pick hit = pick_at(logical_x, logical_y);
			// Our own sprite whether or not anything else is under the point: self_hides_pick means a click
			// here picks up instead of reaching the pick.
			const self_pick self = self_pick_at(logical_x, logical_y, hit);
			probe["on_self_sprite"] = self.on_sprite;
			probe["self_hides_pick"] = self.hides_pick;
			// the generous click-on-self test a left click makes after the pick (pointer_on_self: the sprite box,
			// one tile wide by 52 px up, or the foot tile); true here means a ground click would pick up instead
			probe["on_self_box"] = pointer_on_self(logical_x, logical_y);
			if (hit.identifiable)
			{
				// entity_id always; creature_id (the older key) only when the pick is a creature.
				probe["entity_id"] = hit.id;
				if (!hit.is_player)
				{
					probe["creature_id"] = hit.id;
				}
				probe["is_player"] = hit.is_player;
				probe["dead"] = hit.dead;
				probe["identifiable"] = true;
				probe["attackable"] = hit.attackable;
				probe["interactable"] = hit.interactable;
				if (const remote_entity* remote = remote_of(hit.id); remote != nullptr)
				{
					probe["name"] = remote->display_name;
					if (remote->sim != nullptr)
					{
						// What the nameplate would say, beside true_faction; faction values are entity.h's enum.
						const game::entity& subject = *remote->sim;
						const game::combatant_identity shown = viewed_identity_of(subject, hit.is_player);
						game::combatant_identity plate = shown;
						plate.invulnerable = false; // the plate's own rule: a keeper reads by faction, not green
						const game::relationship rel =
							game::compute_relationship(identity_of(m_player, true), plate);
						probe["true_faction"] = static_cast<int>(subject.get_faction());
						probe["plate_faction"] = static_cast<int>(shown.team);
						probe["plate_criminal"] = hit.is_player && shown.criminal_count > 0;
						probe["plate_relationship"] = rel == game::relationship::enemy      ? "enemy"
						                              : rel == game::relationship::friendly ? "friendly"
						                                                                    : "neutral";
						// The plate's two lines as text, so a harness can assert the identity mask.
						probe["plate_name"] = plate_name_of(*remote);
						probe["plate_allegiance"] = plate_allegiance_of(subject, hit.is_player);
						// what one swing of this entity lasts and what it is doing now: a remote player's swing
						// is re-timed by world_rules, invisible to a screenshot (HB-0315)
						probe["action"] = subject.action();
						if (hit.is_player)
						{
							probe["swing_seconds"] =
								subject.action_duration(static_cast<std::uint8_t>(game::entity_action::attack_combat));
						}
					}
				}
			}
		}
		// Every live ground-field cell, since a field's stage and frame are invisible to a screenshot.
		nlohmann::json fields = nlohmann::json::array();
		for (const spell_player::field_cell_report& cell : m_spells.field_cells())
		{
			nlohmann::json row;
			row["cell"] = cell.cell_id;
			row["field"] = cell.field_id;
			row["effect"] = cell.effect;
			row["tile"] = {cell.tile_x, cell.tile_y};
			row["frame"] = cell.frame;
			row["stage"] = cell.stage_index;
			row["repeating"] = cell.repeating;
			row["life"] = cell.life_seconds;
			row["hold"] = cell.hold_seconds;
			fields.push_back(std::move(row));
		}
		probe["ground_fields"] = std::move(fields);
		probe["self_box"] = nlohmann::json::parse(agent_self_box_json());
		return probe.dump();
	}

	agent_front in_game_screen::agent_front_of_window(const dialog& window)
	{
		// the minimap and the big map name themselves; a modal swallows everything; any other window is a window
		agent_front front;
		front.owner = window.agent_owner();
		if (window.id() == dialog_id::minimap)
		{
			front.kind = std::string(front_kind::minimap);
		}
		else if (window.id() == dialog_id::big_map)
		{
			front.kind = std::string(front_kind::big_map);
		}
		else
		{
			front.kind = std::string(window.tier() == dialog_tier::modal ? front_kind::modal : front_kind::window);
		}
		return front;
	}

	agent_front in_game_screen::agent_front_at(int logical_x, int logical_y)
	{
		// handle_event's order: the bar (unless a window sits over it), then the windows, then the world locks
		constexpr std::string_view screen_owner = "screen:in_game";
		const dialog* window = m_dialogs.agent_front_dialog_at(m_context, logical_x, logical_y);
		const bool windows_first = m_dialogs.has_modal() || m_dialogs.windows_cover_bar(m_context);
		int hud_px = 0;
		int hud_py = 0;
		hud_local_point(logical_x, logical_y, hud_px, hud_py);
		const bool on_bar = m_phase == phase::entered && hud_bar_rect().contains(hud_px, hud_py);
		agent_front front;
		front.owner = std::string(screen_owner);
		if (on_bar && !(windows_first && window != nullptr))
		{
			front.kind = std::string(front_kind::action_bar);
			return front;
		}
		if (window != nullptr)
		{
			return agent_front_of_window(*window);
		}
		if (const dialog* blocker = m_dialogs.agent_world_blocker(); blocker != nullptr)
		{
			return agent_front_of_window(*blocker); // a window that blocks world input (none does today, HB-0362)
		}
		if (m_npc_bar.active())
		{
			front.kind = std::string(front_kind::npc_bar);
		}
		else if (m_shop_npc_guid != 0)
		{
			front.kind = std::string(front_kind::shop_lock);
		}
		else if (m_player_dead)
		{
			front.kind = std::string(front_kind::dead);
		}
		return front;
	}

	std::string in_game_screen::agent_state()
	{
		nlohmann::json state;
		// the first world frame has run: the camera, the map and the player are all real, so a probe is meaningful
		state["spawned"] = m_phase == phase::entered && m_agent_world_frame_drawn;
		if (!m_map_name.empty())
		{
			// `id` is the map's internal name (the only id the client holds); `name` is the localized one
			nlohmann::json map;
			map["id"] = m_map_name;
			map["name"] = localized_map_name();
			map["light"] = std::string(map_environment::map_light_name(m_map_light));
			// the server's pushed levels beside what the sky is actually drawing (sheltered maps draw none)
			map["weather"] = {{"server_clouds01", m_sky_clouds01},
			                  {"server_weather01", m_sky_weather01},
			                  {"clouds01", m_weather.clouds01()},
			                  {"weather01", m_weather.weather01()}};
			state["map"] = std::move(map);
			state["map_id"] = m_map_name; // flat too, since a wait_for condition reads only top-level keys
		}
		state["sky_time01"] = m_sky_time01;
		// set_time_of_day's freeze (lighting only), null while the sky follows the server; flat for wait_for
		state["sky_time_override"] =
			m_agent_sky_time_override ? nlohmann::json(*m_agent_sky_time_override) : nlohmann::json(nullptr);
		if (m_phase == phase::entered)
		{
			state["self_box"] = nlohmann::json::parse(agent_self_box_json());
			// the player's pools, flat so a wait_for state condition can read them (HB-0361)
			state["hp"] = m_vitals.hp;
			state["hp_max"] = m_vitals.max_hp;
			state["mp"] = m_vitals.mp;
			state["mp_max"] = m_vitals.max_mp;
			state["armed_spell"] = nlohmann::json::parse(agent_armed_spell_json());
		}
		nlohmann::json windows = nlohmann::json::array();
		bool modal_open = false;
		for (const dialog_manager::agent_window& window : m_dialogs.agent_open_windows(m_context))
		{
			modal_open = modal_open || window.modal;
			windows.push_back({{"name", window.name},
			                   {"modal", window.modal},
			                   {"x", window.bounds.x},
			                   {"y", window.bounds.y},
			                   {"w", window.bounds.width},
			                   {"h", window.bounds.height}});
		}
		state["windows"] = std::move(windows);
		state["modal_open"] = modal_open;
		return state.dump();
	}

	screen::agent_identity in_game_screen::agent_local_identity() const
	{
		// The character we entered as, plus the object id (0 until apply_spawn).
		agent_identity identity;
		identity.character = m_character;
		identity.object_id = m_phase == phase::entered ? m_player.id() : 0;
		return identity;
	}

	bool in_game_screen::agent_debug_kill()
	{
		if (!m_networked || m_phase != phase::entered)
		{
			return false; // nobody to ask: a local test has no server, and a pre-entry session has no character yet
		}
		// Deliberately the whole implementation: the server's ordinary death messages drive the rest.
		const hb::shared::net::debug_kill_request request;
		m_connection.queue(request.serialize());
		hb::log::info("testing kill requested - asking the server to kill the local player");
		return true;
	}

	std::vector<agent_widget> in_game_screen::agent_widgets()
	{
		// A modal window swallows every event, and the bar does nothing at all before the world is entered:
		// both are "drawn but dead", which is what enabled is for.
		const bool modal = m_dialogs.has_modal();
		const bool live = m_phase == phase::entered && !modal;

		// The HUD bar is reported before the windows, in handle_event's order; rects go through hud_scale_rect.
		const hud_transform transform = hud_bg_transform();
		std::vector<agent_widget> screen_widgets;

		add_widget_value(screen_widgets, "hud.stance", widget_kind::button, {},
		                 hud_scale_rect(transform, hud_stance_rect()),
		                 std::string(m_player.is_combat_stance() ? "combat" : "peace"),
		                 live && !m_player_dead); // a dead player cannot change stance until revive

		// The action grid, named by what each cell DOES rather than by its position, because the position is
		// the thing most likely to move. The two cells with no bound action yet keep an index-based id.
		const std::array<std::string_view, hud_grid_cols * hud_grid_rows> cell_ids{
			"hud.character", "hud.inventory", "hud.spellbook", "hud.action3", "hud.action4", "hud.settings"};
		for (int cell = 0; cell < hud_grid_cols * hud_grid_rows; ++cell)
		{
			// the icon cells carry no text of their own - the id is the handle here, which is exactly why the
			// widget record allows an empty label
			add_widget(screen_widgets, std::string(cell_ids[cell]), widget_kind::button, {},
			           hud_scale_rect(transform, hud_action_cell_rect(cell)), live);
		}

		// The status icon row through the same transform; display-only slots.
		m_status_icons.agent_widgets(screen_widgets,
		                             [this, &transform](const rect& r) { return hud_scale_rect(transform, r); });

		// The NPC bar after the HUD, as handle_event reaches it; its rects are already logical.
		m_npc_bar.agent_widgets(screen_widgets, live);
		constexpr std::string_view screen_owner = "screen:in_game";
		set_widget_owner(screen_widgets, 0, screen_owner); // the dialog entries already name themselves

		std::vector<agent_widget> windows = m_dialogs.agent_widgets(m_context);
		std::vector<agent_widget> out;
		out.reserve(screen_widgets.size() + windows.size());
		// windows drawn over the bar are hit first, as a modal is
		const bool windows_first = modal || m_dialogs.windows_cover_bar(m_context);
		// what a click at each centre reaches first, when it is not the widget's own surface (HB-0122)
		if (windows_first)
		{
			for (agent_widget& widget : screen_widgets)
			{
				widget.covered_by = m_dialogs.agent_front_owner_at(m_context, widget.bounds.x + widget.bounds.width / 2,
				                                                   widget.bounds.y + widget.bounds.height / 2);
			}
		}
		else
		{
			for (agent_widget& widget : windows)
			{
				int hud_px = 0;
				int hud_py = 0;
				hud_local_point(widget.bounds.x + widget.bounds.width / 2, widget.bounds.y + widget.bounds.height / 2,
				                hud_px, hud_py);
				if (widget.covered_by.empty() && hud_bar_rect().contains(hud_px, hud_py))
				{
					widget.covered_by = screen_owner; // the action bar is drawn, and hit, over the windows
				}
			}
		}
		std::vector<agent_widget>& first = windows_first ? windows : screen_widgets;
		std::vector<agent_widget>& second = windows_first ? screen_widgets : windows;
		out.insert(out.end(), std::make_move_iterator(first.begin()), std::make_move_iterator(first.end()));
		out.insert(out.end(), std::make_move_iterator(second.begin()), std::make_move_iterator(second.end()));
		return out;
	}

	//-----------------------------------------------------------------------------
	// agent bridge: the world commands (HB-0103, HB-0121, HB-0127, HB-0319)
	//-----------------------------------------------------------------------------

	bool in_game_screen::agent_world(const agent_world_request& request, std::string& reply_json, std::string& error)
	{
		if (m_phase != phase::entered)
		{
			error = "this command needs the entered world";
			return false;
		}
		switch (request.command)
		{
		case agent_world_command::entities:
			reply_json = agent_entities(request);
			return true;
		case agent_world_command::tile_to_screen:
			reply_json = agent_tile_to_screen(request.tile_x, request.tile_y);
			return true;
		case agent_world_command::walk_to:
			return agent_walk_to(request.tile_x, request.tile_y, reply_json, error);
		case agent_world_command::set_time_of_day:
			reply_json = agent_set_time_of_day(request.time01);
			return true;
		default:
			error = "unknown world command";
			return false;
		}
	}

	in_game_screen::agent_click_point in_game_screen::agent_point_from_view(int view_x, int view_y) const
	{
		// pick_at runs logical -> world aspect -> * zoom; this runs it backwards, then on to the output pixel
		agent_click_point point;
		const int world_x = static_cast<int>(std::lround(view_x / m_camera_zoom));
		const int world_y = static_cast<int>(std::lround(view_y / m_camera_zoom));
		m_context.target.map_world_to_ui(world_x, world_y, point.logical_x, point.logical_y);
		m_context.target.logical_to_output(point.logical_x, point.logical_y, point.window_x, point.window_y);
		return point;
	}

	bool in_game_screen::agent_view_on_screen(int view_x, int view_y) const
	{
		return view_x >= 0 && view_y >= 0 && view_x < m_camera.view_width() && view_y < m_camera.view_height();
	}

	std::string_view in_game_screen::agent_entity_kind(const remote_entity& remote) const
	{
		if (!remote.is_creature)
		{
			return entity_kind::player;
		}
		// an npc is a creature with authored dialogue, hostile or not (npc_interactable adds the live verdict)
		return remote.creature_id != 0 && !m_context.content.offerings_of(remote.creature_id).empty()
		           ? entity_kind::npc
		           : entity_kind::creature;
	}

	std::string_view in_game_screen::agent_click_action(const cursor_pick& hit, int logical_x, int logical_y)
	{
		// handle_event's left-click order once the pick is ours: attack, talk, else the ground click's fall-through
		if (hit.attackable)
		{
			return "attack";
		}
		if (hit.interactable)
		{
			return "talk";
		}
		if (object_at(logical_x, logical_y, object_pick_filter::interactive) != 0)
		{
			return "use_object";
		}
		return pointer_on_self(logical_x, logical_y) ? "pickup" : "move";
	}

	in_game_screen::agent_entity_aim in_game_screen::agent_aim_at(std::uint32_t object_id, const remote_entity& remote)
	{
		agent_entity_aim aim;
		const game::entity& subject = *remote.sim;
		const std::vector<entity_hitmask::solid_point> candidates =
			m_hitmask.aim_points(subject, !remote.is_creature, std::numeric_limits<std::size_t>::max());
		if (candidates.empty())
		{
			aim.blocked_by = "no_art";
			return aim;
		}
		const world_point foot = entity_render_center(subject, 0.0, tile_pixels);
		const int foot_x = m_camera.to_screen_x(foot.x);
		const int foot_y = m_camera.to_screen_y(foot.y);
		// spread the tries from the silhouette's middle outward, so a window over the head still finds the legs
		const std::size_t tries = std::min(agent_aim_tries, candidates.size());
		for (std::size_t attempt = 0; attempt < tries; ++attempt)
		{
			const entity_hitmask::solid_point& candidate = candidates[attempt * candidates.size() / tries];
			const int view_x = foot_x + candidate.rel_x;
			const int view_y = foot_y + candidate.rel_y;
			agent_click_point point = agent_point_from_view(view_x, view_y);
			const bool first = attempt == 0;
			if (first)
			{
				aim.point = point;
			}
			std::string blocked;
			if (!agent_view_on_screen(view_x, view_y))
			{
				blocked = "off_screen";
			}
			else
			{
				// the bridge's own route for a space:"window" click: the OUTPUT pixel back through output_to_logical
				m_context.target.output_to_logical(point.window_x, point.window_y, point.logical_x, point.logical_y);
				const agent_front front = agent_front_at(point.logical_x, point.logical_y);
				if (front.kind != front_kind::world)
				{
					blocked = front.kind == front_kind::window || front.kind == front_kind::modal ? front.owner
					                                                                           : front.kind;
				}
				else
				{
					const cursor_pick hit = pick_at(point.logical_x, point.logical_y);
					if (hit.id != object_id)
					{
						blocked = hit.id == 0 ? std::string("missed") : std::format("entity:{}", hit.id);
					}
					else if (self_pick_at(point.logical_x, point.logical_y, hit).hides_pick)
					{
						blocked = "self";
					}
				}
			}
			if (blocked.empty())
			{
				aim.found = true;
				aim.point = point;
				aim.blocked_by.clear();
				return aim;
			}
			if (first)
			{
				aim.blocked_by = std::move(blocked);
			}
		}
		return aim;
	}

	void in_game_screen::agent_self_box(agent_click_point& top_left, agent_click_point& bottom_right) const
	{
		// pointer_on_self's box, in the view space it tests in
		const world_point foot = entity_render_center(m_player, 0.0, tile_pixels);
		const int foot_x = m_camera.to_screen_x(foot.x);
		const int foot_y = m_camera.to_screen_y(foot.y);
		top_left = agent_point_from_view(foot_x - self_pick_half_width, foot_y - self_pick_height_up);
		bottom_right = agent_point_from_view(foot_x + self_pick_half_width, foot_y + self_pick_height_down);
	}

	std::string in_game_screen::agent_self_box_json() const
	{
		agent_click_point top_left;
		agent_click_point bottom_right;
		agent_self_box(top_left, bottom_right);
		const nlohmann::json box = {
			{"logical",
			 {{"x", top_left.logical_x},
			  {"y", top_left.logical_y},
			  {"w", bottom_right.logical_x - top_left.logical_x},
			  {"h", bottom_right.logical_y - top_left.logical_y}}},
			{"window",
			 {{"x", top_left.window_x},
			  {"y", top_left.window_y},
			  {"w", bottom_right.window_x - top_left.window_x},
			  {"h", bottom_right.window_y - top_left.window_y}}},
			// a click on the foot tile is a click on yourself too, wherever the box ends
			{"foot_tile", {static_cast<int>(m_player.tile_x()), static_cast<int>(m_player.tile_y())}}};
		return box.dump();
	}

	std::string in_game_screen::agent_armed_spell_json() const
	{
		if (m_cast_spell_id.empty())
		{
			return nlohmann::json(nullptr).dump();
		}
		// the internal name from the content cache; a local-only arm (no server spell) is known by its display id
		const hb::shared::net::spell_cache_row* row =
			m_cast_spell_row_id != 0 ? m_context.content.spell_of(m_cast_spell_row_id) : nullptr;
		const nlohmann::json armed = {
			{"id", m_cast_spell_row_id},
			{"name", row != nullptr ? row->spell_name : m_cast_spell_id},
			{"display_id", m_cast_spell_id},
			{"state", m_cast_arm == spell_arm_state::released ? "released" : "armed"}};
		return armed.dump();
	}

	std::string in_game_screen::agent_entities(const agent_world_request& request)
	{
		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		const auto wanted = [&request](std::string_view kind)
		{
			return request.kinds.empty() || std::ranges::find(request.kinds, kind) != request.kinds.end();
		};
		const auto in_radius = [&request](int distance)
		{
			return !request.radius_tiles || distance <= *request.radius_tiles;
		};
		const auto point_json = [](const agent_click_point& point)
		{
			return nlohmann::json{{"logical", {point.logical_x, point.logical_y}},
			                      {"window", {point.window_x, point.window_y}}};
		};
		// (distance, object id) orders the rows nearest first, ties by id so a reply is stable
		std::vector<std::pair<std::pair<int, std::uint32_t>, nlohmann::json>> rows;
		for (const auto& [object_id, remote] : m_remote_entities)
		{
			if (remote.sim == nullptr)
			{
				continue;
			}
			const std::string_view kind = agent_entity_kind(remote);
			const game::entity& subject = *remote.sim;
			const int distance = game::chebyshev_distance(player_x, player_y, subject.tile_x(), subject.tile_y());
			if (!wanted(kind) || !in_radius(distance))
			{
				continue;
			}
			const world_point foot = entity_render_center(subject, 0.0, tile_pixels);
			const bool on_screen =
				agent_view_on_screen(m_camera.to_screen_x(foot.x), m_camera.to_screen_y(foot.y));
			if (request.on_screen_only && !on_screen)
			{
				continue;
			}
			nlohmann::json row;
			row["object_id"] = object_id;
			row["kind"] = kind;
			// RAW, never localized: a player's streamed name, a creature's template internal name
			std::string name = remote.display_name;
			if (remote.is_creature)
			{
				if (const hb::shared::net::creature_cache_row* tmpl = m_context.content.creature_of(remote.creature_id))
				{
					name = tmpl->internal_name;
				}
				else if (const game::entity_entry* registered = m_context.entity_registry.entry_of(subject.display_id()))
				{
					name = registered->internal_name;
				}
				row["creature_id"] = remote.creature_id;
			}
			row["name"] = std::move(name);
			row["display_id"] = subject.display_id();
			row["tile"] = {static_cast<int>(subject.tile_x()), static_cast<int>(subject.tile_y())};
			row["distance"] = distance;
			if (remote.hp >= 0)
			{
				row["hp"] = remote.hp;
			}
			if (remote.max_hp >= 0)
			{
				row["max_hp"] = remote.max_hp;
			}
			row["alive"] = !remote.dead;
			row["dead"] = remote.dead;
			row["attackable"] = attackable_target(remote);
			row["interactable"] = npc_interactable(remote);
			row["on_screen"] = on_screen;
			const agent_entity_aim aim = agent_aim_at(object_id, remote);
			row["clickable"] = aim.found;
			row["point"] = point_json(aim.point);
			if (aim.found)
			{
				row["click_action"] = agent_click_action(pick_at(aim.point.logical_x, aim.point.logical_y),
				                                         aim.point.logical_x, aim.point.logical_y);
			}
			else
			{
				row["blocked_by"] = aim.blocked_by;
			}
			rows.emplace_back(std::pair{distance, object_id}, std::move(row));
		}
		if (wanted(entity_kind::item))
		{
			for (const auto& [instance_id, item] : m_ground_items)
			{
				const int distance = game::chebyshev_distance(player_x, player_y, item.tile_x, item.tile_y);
				const int view_x = m_camera.to_screen_x(item.tile_x * tile_pixels + tile_pixels / 2.0);
				const int view_y = m_camera.to_screen_y(item.tile_y * tile_pixels + tile_pixels / 2.0);
				const bool on_screen = agent_view_on_screen(view_x, view_y);
				if (!in_radius(distance) || (request.on_screen_only && !on_screen))
				{
					continue;
				}
				nlohmann::json row;
				row["object_id"] = instance_id;
				row["kind"] = entity_kind::item;
				row["name"] = item.item_name; // the internal name, raw
				row["item_id"] = item.item_id;
				row["quantity"] = item.quantity;
				row["z"] = item.z;
				row["tile"] = {item.tile_x, item.tile_y};
				row["distance"] = distance;
				row["on_screen"] = on_screen;
				// an item is picked up by standing on it and clicking yourself: the point is its TILE centre
				row["clickable"] = false;
				row["point"] = point_json(agent_point_from_view(view_x, view_y));
				row["point_kind"] = "tile";
				rows.emplace_back(std::pair{distance, instance_id}, std::move(row));
			}
		}
		std::ranges::sort(rows, {}, [](const auto& row) { return row.first; });
		const std::size_t total = rows.size();
		const std::size_t kept = std::min(total, request.max_count.value_or(total));
		nlohmann::json entities = nlohmann::json::array();
		for (std::size_t index = 0; index < kept; ++index)
		{
			entities.push_back(std::move(rows[index].second));
		}
		nlohmann::json reply;
		reply["player_tile"] = {player_x, player_y};
		reply["total"] = total;
		reply["count"] = kept;
		reply["truncated"] = kept < total;
		reply["entities"] = std::move(entities);
		return reply.dump();
	}

	std::string in_game_screen::agent_tile_to_screen(int tile_x, int tile_y)
	{
		// the tile's centre through the camera the renderer draws with, then into the click spaces
		const int view_x = m_camera.to_screen_x(tile_x * tile_pixels + tile_pixels / 2.0);
		const int view_y = m_camera.to_screen_y(tile_y * tile_pixels + tile_pixels / 2.0);
		const agent_click_point point = agent_point_from_view(view_x, view_y);
		const bool on_screen = agent_view_on_screen(view_x, view_y);
		nlohmann::json reply;
		reply["tile"] = {tile_x, tile_y};
		reply["in_bounds"] = m_map.in_bounds(tile_x, tile_y);
		reply["on_screen"] = on_screen;
		reply["logical"] = {point.logical_x, point.logical_y};
		reply["window"] = {point.window_x, point.window_y};
		reply["player_tile"] = {static_cast<int>(m_player.tile_x()), static_cast<int>(m_player.tile_y())};
		if (on_screen)
		{
			// what a space:"window" click at that pixel reaches, by the bridge's own route
			int logical_x = 0;
			int logical_y = 0;
			m_context.target.output_to_logical(point.window_x, point.window_y, logical_x, logical_y);
			const game::tile_coord resolved = tile_at_screen(logical_x, logical_y);
			reply["resolves_to"] = {resolved.x, resolved.y};
			reply["round_trip"] = resolved.x == tile_x && resolved.y == tile_y;
			const agent_front front = agent_front_at(logical_x, logical_y);
			reply["front"] = {{"kind", front.kind}, {"owner", front.owner}};
			const cursor_pick hit = pick_at(logical_x, logical_y);
			const self_pick self = self_pick_at(logical_x, logical_y, hit);
			reply["on_self"] = self.on_sprite || pointer_on_self(logical_x, logical_y);
			if (hit.identifiable && !self.hides_pick)
			{
				reply["entity_id"] = hit.id;
			}
		}
		return reply.dump();
	}

	bool in_game_screen::agent_walk_to(int tile_x, int tile_y, std::string& reply_json, std::string& error)
	{
		// the locks a ground click meets, as errors: walk_to never silently does nothing
		if (m_player_dead)
		{
			error = "walk_to refused: the player is dead";
			return false;
		}
		if (m_warp_fade != warp_fade::none)
		{
			error = "walk_to refused: a teleport is in progress";
			return false;
		}
		if (!m_map.in_bounds(tile_x, tile_y))
		{
			error = std::format("walk_to refused: ({},{}) is outside the map", tile_x, tile_y);
			return false;
		}
		if (m_shop_npc_guid != 0 || m_npc_bar.active())
		{
			error = "walk_to refused: an open shop or conversation pins the player";
			return false;
		}
		if (is_charging_spell() || m_cast_lock_seconds > 0.0)
		{
			error = "walk_to refused: the player is casting";
			return false;
		}
		const int from_x = m_player.tile_x();
		const int from_y = m_player.tile_y();
		// a plain ground click's intent reset: no queued swing, talk or object use rides along
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		m_pending_interact_id = 0;
		set_pending_object_use(0, pending_use_walk_to);
		m_mouse_held = false;
		m_agent_walk_outcome = agent_walk_outcome::none;
		m_agent_walk_source = agent_walk_source_bridge;
		issue_move_to(tile_x, tile_y);
		m_agent_walk_source = agent_walk_source_order;
		const game::tile_coord goal{tile_x, tile_y};
		nlohmann::json reply;
		reply["goal"] = {tile_x, tile_y};
		reply["from"] = {from_x, from_y};
		reply["map"] = m_map_name;
		switch (m_agent_walk_outcome)
		{
		case agent_walk_outcome::started:
			reply["status"] = "walking";
			reply["path_len"] = m_path.size();
			reply["reachable"] = !m_path.empty() && m_path.back() == goal;
			break;
		case agent_walk_outcome::here:
			reply["status"] = "arrived";
			reply["path_len"] = 0;
			reply["reachable"] = true;
			// the follower still gets its end event, as for any arrival
			m_agent_walk.active = true;
			m_agent_walk.goal = goal;
			m_agent_walk.map = m_map_name;
			agent_walk_end("arrived");
			break;
		case agent_walk_outcome::refused:
			error = std::format("walk_to refused: only a teleport leads to ({},{})", tile_x, tile_y);
			return false;
		case agent_walk_outcome::no_path:
			error = std::format("walk_to: no step leads nearer to ({},{})", tile_x, tile_y);
			return false;
		case agent_walk_outcome::none:
		default:
			error = "walk_to: the move was not taken (dead, teleporting or casting)";
			return false;
		}
		reply_json = reply.dump();
		return true;
	}

	std::string in_game_screen::agent_set_time_of_day(std::optional<double> time01)
	{
		m_agent_sky_time_override = time01;
		if (time01)
		{
			m_sky_time01 = *time01;
			m_sky_time_correction = 0.0;
			m_sky_correction_seconds = 0.0;
		}
		else
		{
			// forget the pace, so the next world_clock push SNAPS to the server instead of easing from the freeze
			m_sky_day_seconds = 0.0;
			m_sky_night_seconds = 0.0;
		}
		nlohmann::json reply;
		reply["sky_time_override"] = time01 ? nlohmann::json(*time01) : nlohmann::json(nullptr);
		reply["sky_time01"] = m_sky_time01;
		// only a cycle map's light follows the clock; indoor and night maps hold their own
		reply["map_light"] = std::string(map_environment::map_light_name(m_map_light));
		return reply.dump();
	}

	void in_game_screen::agent_walk_ordered()
	{
		m_agent_walk_outcome = m_path.empty() ? agent_walk_outcome::no_path : agent_walk_outcome::started;
		if (m_agent_walk.active && m_agent_walk.goal == m_move_goal && m_agent_walk.map == m_map_name)
		{
			// a re-path to the same goal is the same walk - unless no step leads on from here
			m_agent_walk.stop_hint = {};
			if (m_path.empty() && !(m_player.tile_x() == m_move_goal.x && m_player.tile_y() == m_move_goal.y))
			{
				agent_walk_end("blocked");
			}
			return;
		}
		agent_walk_end("new_order");
		m_agent_walk.active = true;
		m_agent_walk.goal = m_move_goal;
		m_agent_walk.map = m_map_name;
		m_agent_walk.stop_hint = {};
		journal_record(journal_channel::state_player, "walk_started", [&](journal_fields& fields)
		{
			fields.add("from_x", m_player.tile_x())
				.add("from_y", m_player.tile_y())
				.add("goal_x", m_move_goal.x)
				.add("goal_y", m_move_goal.y)
				.add("path_len", m_path.size())
				.add("reachable", !m_path.empty() && m_path.back() == m_move_goal)
				.add("source", m_agent_walk_source);
		});
		if (m_path.empty())
		{
			agent_walk_end("blocked");
		}
	}

	void in_game_screen::agent_walk_hint(std::string_view reason)
	{
		if (m_agent_walk.active)
		{
			m_agent_walk.stop_hint = reason;
		}
	}

	void in_game_screen::agent_walk_end(std::string_view reason)
	{
		if (!m_agent_walk.active)
		{
			return;
		}
		constexpr std::string_view arrived_reason = "arrived";
		const bool arrived = reason == arrived_reason;
		journal_record(journal_channel::state_player, arrived ? "walk_arrived" : "walk_stopped",
		               [&](journal_fields& fields)
		{
			fields.add("tile_x", m_player.tile_x())
				.add("tile_y", m_player.tile_y())
				.add("goal_x", m_agent_walk.goal.x)
				.add("goal_y", m_agent_walk.goal.y)
				.add("arrived", arrived);
			if (!arrived)
			{
				fields.add("reason", reason);
			}
		});
		m_agent_walk.active = false;
		m_agent_walk.stop_hint = {};
	}

	void in_game_screen::agent_walk_watch()
	{
		if (!m_agent_walk.active)
		{
			return;
		}
		if (m_map_name != m_agent_walk.map)
		{
			agent_walk_end("map_changed");
			return;
		}
		if (m_player_dead)
		{
			agent_walk_end("dead");
			return;
		}
		if (m_path_index < m_path.size() || m_player.is_moving())
		{
			return; // still stepping (a flinch or a wind-up pauses the path without spending it)
		}
		// a teleport goal is reached on ANY tile of its cluster: one cluster is one warp (HB-0348)
		if ((m_player.tile_x() == m_agent_walk.goal.x && m_player.tile_y() == m_agent_walk.goal.y)
		    || teleport_cluster_at(m_agent_walk.goal).contains(pack_tile(m_player.tile_x(), m_player.tile_y())))
		{
			agent_walk_end("arrived");
			return;
		}
		// a path walked to its end short of the goal found no way on; a path CLEARED was taken over by an action
		const std::string_view inferred = m_path.empty() ? std::string_view("interrupted") : std::string_view("blocked");
		agent_walk_end(m_agent_walk.stop_hint.empty() ? inferred : m_agent_walk.stop_hint);
	}
#endif

} // namespace hb::client
