#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "entity_renderer.h"
#include "font_cache.h" // the glyph-atlas size cache: post-scaled text takes its atlas from here
#include "item_art.h"   // color_of_piece: the ground label's name ink (HB-0840)
#include "item_text.h"  // instance_name: the ground label names the copy as the tooltip does
#include "lang.h"
#include "renderer.h"
#include "sprite.h"
#include "ui_colors.h"  // element_color - the palette a spell's damage number is tinted from
#include "ui_effects.h" // ease_out_cubic - the damage number's climb

#include "shared/game/entity_registry.h"
#include "shared/game/item.h" // item_type::currency: a gold stack labels its amount
#include "shared/game/relationship.h"
#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>

// The in-game screen's world overlays: name plates and allegiance, ground labels, entity overlays, damage readouts.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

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
			case game::faction::aresden:
				return std::string(lang::get("world.faction.aresden_criminal"));
			case game::faction::elvine:
				return std::string(lang::get("world.faction.elvine_criminal"));
			default:
				return std::string(lang::get("world.faction.criminal"));
			}
		}
		// a faction-aligned CREATURE is a town guard - always a combatant; a faction PLAYER reads their own
		// engagement (civilian / combatant).
		const bool combatant = is_player ? (eng == game::engagement::combatant) : true;
		switch (team)
		{
		case game::faction::traveler:
			return std::string(lang::get("world.faction.traveler"));
		case game::faction::neutral:
			return std::string(lang::get("world.faction.neutral"));
		case game::faction::enemy:
			return std::string(lang::get("world.faction.enemy"));
		case game::faction::aresden:
			return std::string(lang::get(combatant ? "world.faction.aresden_combatant"
			                                       : "world.faction.aresden_civilian"));
		case game::faction::elvine:
			return std::string(lang::get(combatant ? "world.faction.elvine_combatant"
			                                       : "world.faction.elvine_civilian"));
		default:
			return std::string(lang::get("world.faction.neutral"));
		}
	}

	double in_game_screen::ease_out_back(double t)
	{
		constexpr double c1 = 1.70158;
		constexpr double c3 = c1 + 1.0;
		const double u = t - 1.0;
		return 1.0 + c3 * u * u * u + c1 * u * u;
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
		return is_heal ? "+" + std::to_string(amount)
		               : lang::format("world.damage_readout", {std::to_string(amount)});
	}

	std::string in_game_screen::readout_text_of(int amount, bool is_heal, readout_pool pool)
	{
		if (pool == readout_pool::experience)
		{
			return lang::format("world.readout.experience", {std::to_string(amount)});
		}
		return damage_readout_text(amount, is_heal || pool != readout_pool::none);
	}

	color in_game_screen::progress_readout_color(readout_pool pool)
	{
		switch (pool)
		{
		case readout_pool::mana:
			return ui_colors::mana_number;
		case readout_pool::stamina:
			return ui_colors::stamina_number;
		case readout_pool::experience:
			return ui_colors::experience_number;
		default:
			return ui_colors::heal_number;
		}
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
		m_ground_label_plates.clear();
		if (!ground_names_visible())
		{
			return;
		}
		const float world_scale = world_text_scale();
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
		// widths are cached per text and scale, so a frame only looks them up
		font& draw_font = world_label_font(world_scale);
		if (m_ground_label_width_scale != world_scale)
		{
			m_ground_label_widths.clear();
			m_ground_label_width_scale = world_scale;
		}
		const world_label_style style = world_label_style_at(world_scale, ui_colors::ground_label_plate);
		const float text_h = static_cast<float>(draw_font.get_line_height()) * world_scale;
		std::vector<placed_label> labels;
		labels.reserve(tiles.size());
		for (const auto& [key, slot] : tiles)
		{
			if (slot.top == nullptr)
			{
				continue;
			}
			// the item name the tooltip shows (item_text::display_name): localized through the content cache, raw
			// until delivered (.claude/design/plans/partial/cache-system.md)
			std::string text = item_text::instance_name(m_context.content, slot.top->item_name, slot.top->affix_id);
			if (text.empty())
			{
				continue;
			}
			// a currency stack names its amount, the gold tooltip's grouped number (HB-0497)
			const hb::shared::net::item_cache_row* def =
				slot.top->item_id > 0 && slot.top->item_id <= std::numeric_limits<std::uint16_t>::max()
					? m_context.content.item_of(static_cast<std::uint16_t>(slot.top->item_id))
					: nullptr;
			if (def != nullptr && def->item_type == static_cast<std::uint16_t>(hb::shared::game::item_type::currency))
			{
				text = item_text::currency_label(text, static_cast<int>(slot.top->quantity));
			}
			if (slot.count > 1)
			{
				text += ground_label_stack_ellipsis;
			}
			auto width = m_ground_label_widths.find(text);
			if (width == m_ground_label_widths.end())
			{
				width = m_ground_label_widths
				            .emplace(text, static_cast<float>(draw_font.measure_text(text)) * world_scale)
				            .first;
			}
			// A world distance above the tile centre, so the label holds its place at any zoom.
			const int world_cx = slot.top->tile_x * tile_pixels + tile_pixels / 2;
			const int world_cy = slot.top->tile_y * tile_pixels + tile_pixels / 2;
			const label_point anchor = world_label_anchor(world_cx, world_cy);
			const float top_y = anchor.y - static_cast<float>(ground_label_gap_pixels) * world_scale;
			const world_label_box box = world_label_box_at(anchor.x, top_y - style.pad_y, width->second, text_h, style);
			// HB-0840: an affixed copy's name in the pale version of its tint (the ground colour is already its override)
			const color ink = item_text::name_ink(
				item_art::color_of_piece(m_context.content, static_cast<int>(slot.top->item_id), slot.top->color_id),
				slot.top->affix_id, style.ink);
			labels.push_back(placed_label{std::move(text), slot.top->tile_x, slot.top->tile_y, box.left, box.top,
			                              box.width, box.height, ink});
		}
		separate_ground_labels(labels, static_cast<float>(ground_label_spacing) * world_scale);
		m_ground_label_plates = std::move(labels);
		const placed_label* hovered = ground_label_at(m_context.mouse_x, m_context.mouse_y);
		for (const placed_label& label : m_ground_label_plates)
		{
			world_label_style shown = style;
			shown.ink = label.ink;
			if (&label == hovered)
			{
				shown.plate = ui_colors::ground_label_plate_hover;
			}
			draw_world_label(target, draw_font, label.text,
			                 world_label_box{label.left, label.top, label.width, label.height}, shown);
		}
	}

	font& in_game_screen::world_label_font(float world_scale)
	{
		// The pinned face carries the logical metrics; the atlas is baked at the world scale. A smaller face than
		// font_regular (HB-0497).
		return m_context.fonts.at(font_face::general,
		                          m_context.font_regular.get_pixel_height() - world_label_font_reduction, world_scale);
	}

	world_label_style in_game_screen::world_label_style_at(float world_scale, const color& plate)
	{
		return world_label_style{.pad_x = static_cast<float>(world_label_pad_x) * world_scale,
		                         .pad_y = static_cast<float>(world_label_pad_y) * world_scale,
		                         .scale = world_scale,
		                         .plate = plate,
		                         .ink = ui_colors::ground_label_ink};
	}

	in_game_screen::label_point in_game_screen::world_label_anchor(int world_x, int world_y) const
	{
		const float zoom = m_camera_zoom;
		return label_point{static_cast<float>(m_camera.to_screen_x(world_x)) / zoom * overlay_scale(),
		                   static_cast<float>(m_camera.to_screen_y(world_y)) / zoom};
	}

	const in_game_screen::placed_label* in_game_screen::ground_label_at(int ui_x, int ui_y) const
	{
		const float x = static_cast<float>(ui_x);
		const float y = static_cast<float>(ui_y);
		// the last drawn is on top, so search back to front
		for (auto label = m_ground_label_plates.rbegin(); label != m_ground_label_plates.rend(); ++label)
		{
			if (x >= label->left && x < label->left + label->width && y >= label->top && y < label->top + label->height)
			{
				return &*label;
			}
		}
		return nullptr;
	}

	void in_game_screen::separate_ground_labels(std::vector<placed_label>& labels, float spacing)
	{
		// top to bottom, each plate settles below any earlier one it would overlap - Diablo 2's stacking, so a pile
		// reads as a short column of names over the items rather than one smear
		std::sort(labels.begin(), labels.end(),
		          [](const placed_label& a, const placed_label& b) { return a.top < b.top; });
		for (std::size_t index = 0; index < labels.size(); ++index)
		{
			placed_label& mine = labels[index];
			bool moved = true;
			while (moved)
			{
				moved = false;
				for (std::size_t earlier = 0; earlier < index; ++earlier)
				{
					const placed_label& other = labels[earlier];
					const bool across = mine.left < other.left + other.width && other.left < mine.left + mine.width;
					const bool down = mine.top < other.top + other.height + spacing && other.top < mine.top + mine.height;
					if (across && down)
					{
						mine.top = other.top + other.height + spacing;
						moved = true;
					}
				}
			}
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
		// the world layer composites shifted back by the camera's sub-pixel remainder (end_world_layer), so the
		// overlay takes the same shift or it saw-tooths up to a world pixel against its sprite (HB-0452)
		const double world_x = static_cast<double>(m_camera.to_screen_x(foot.x)) - m_camera.subpixel_x();
		const double world_y = static_cast<double>(m_camera.to_screen_y(foot.y)) - m_camera.subpixel_y();
		center_x = static_cast<float>(world_x) / m_camera_zoom * overlay_scale();
		foot_y = static_cast<float>(world_y) / m_camera_zoom;
	}

	void in_game_screen::draw_interaction_indicators(renderer& target, double extra_seconds)
	{
		sprite& bubble = m_context.ui_widgets[ui_widgets::interaction_indicator];
		const float world_scale = world_text_scale();
		// one clock for every NPC, so all indicators fill and bob in step
		const auto frame = static_cast<std::size_t>(m_interaction_indicator_timer / interaction_indicator_frame_seconds)
		                   % ui_widgets::interaction_indicator_frame_count;
		const double bob = interaction_indicator_bob_pixels
		                   * std::sin(2.0 * std::numbers::pi * m_interaction_indicator_timer
		                              / interaction_indicator_cycle_seconds);
		const auto piece = bubble.get_frame(frame);
		const float width = static_cast<float>(piece.logical_width()) * world_scale;
		const float height = static_cast<float>(piece.logical_height()) * world_scale;
		for (auto& [id, remote] : m_remote_entities)
		{
			if (remote.sim == nullptr || !npc_shows_interaction_indicator(remote))
			{
				continue;
			}
			float center_x = 0.0f;
			float foot_y = 0.0f;
			entity_overlay_anchor(*remote.sim, extra_seconds, center_x, foot_y);
			// the tail tip (bottom centre) sits a gap above the head, riding the bob
			const double head_y = foot_y + m_hitmask.silhouette_top(*remote.sim, !remote.is_creature);
			const float tail_y =
				static_cast<float>(head_y - (interaction_indicator_head_gap_pixels + bob) * world_scale);
			const rect dest{static_cast<int>(std::lround(center_x - width / 2.0f)),
			                static_cast<int>(std::lround(tail_y - height)), static_cast<int>(std::lround(width)),
			                static_cast<int>(std::lround(height))};
			bubble.draw_scaled(target, frame, dest);
		}
	}

	void in_game_screen::draw_entity_overlays(renderer& target, double extra_seconds)
	{
		const float zoom = m_camera_zoom;
		// Everything drawn here is a world object and scales with the world.
		const float world_scale = world_text_scale();

		// The frame's pick: only its name is shown, for players and corpses too.

		// The hovered entity's nameplate below it: the name (red for a criminal), a creature's script subtitle lines,
		// then the faction.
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
				const plate_heading heading = plate_heading_of(found->second);
				const std::string& name = heading.name;
				if (!name.empty())
				{
					const float line_height = static_cast<float>(label_font.get_line_height());
					const float name_scale =
						std::max(0.5f, (line_height - name_font_reduction_pixels) / line_height);
					// The plate is a world object, so its reduction multiplies by the world scale.
					const float plate_scale = name_scale * world_scale;
					// Take the atlas baked at exactly plate_scale; the metrics stay in logical units.
					font& plate_font =
						m_context.fonts.at(font_face::general, label_font.get_pixel_height(), plate_scale);
					const float scaled_line =
						line_height * plate_scale + static_cast<float>(nameplate_line_gap_pixels) * world_scale;
					// The same anchor as the say bubble; the drop below the foot is a world distance.
					float center_x = 0.0f;
					float foot_y = 0.0f;
					entity_overlay_anchor(subject, extra_seconds, center_x, foot_y);
					const float top_y = foot_y + static_cast<float>(creature_name_gap_pixels) * world_scale;

					// a centered, shadowed line helper; `width` is the line's logical measure at this plate font
					const auto draw_line = [&](const std::string& text, int width, float y, color tint)
					{
						const float x = center_x - static_cast<float>(width) * plate_scale / 2.0f;
						plate_font.draw_text_scaled_shadowed(target, text, x, y, plate_scale, tint,
						                                     ui_colors::nameplate_shadow);
					};

					// The whole plate comes from one identity, so Illusion (#80 / #90) cannot mix honest and lying
					// parts.
					const game::combatant_identity displayed = viewed_identity_of(subject, subject_is_player);

					// line 1: the name - white, or red for a flagged criminal player
					const bool is_criminal = subject_is_player && displayed.criminal_count > 0;
					draw_line(name, plate_font.measure_text(name), top_y,
					          is_criminal ? ui_colors::nameplate_criminal : ui_colors::nameplate_name);

					// The script subtitle lines (HB-0395), slot order, each in its own colour; measured once per text
					// or scale change, so only the draw runs per frame.
					subtitle_plate& subtitles = subtitle_plate_of(found->second);
					measure_subtitle_plate(subtitles, plate_font, plate_scale);
					float faction_y = top_y + scaled_line;
					// HB-0638: the title sits right under the name, in the conversation panel's role colour
					if (!heading.role.empty())
					{
						if (heading.role != m_plate_role_text || plate_scale != m_plate_role_scale)
						{
							m_plate_role_text = heading.role;
							m_plate_role_scale = plate_scale;
							m_plate_role_width = plate_font.measure_text(heading.role);
						}
						draw_line(heading.role, m_plate_role_width, faction_y, ui_colors::gold_label);
						faction_y += scaled_line;
					}
					// HB-0430: a summon's gold subtitle, with its remaining lifetime beneath for the summoner alone
					if (found->second.summoned)
					{
						const std::string summoned_label(lang::get("world.summon.subtitle"));
						draw_line(summoned_label, plate_font.measure_text(summoned_label), faction_y,
						          ui_colors::subtitle_default_gold);
						faction_y += scaled_line;
						const std::string countdown = plate_summon_countdown_of(found->second);
						if (!countdown.empty())
						{
							draw_line(countdown, plate_font.measure_text(countdown), faction_y,
							          ui_colors::subtitle_default_gold);
							faction_y += scaled_line;
						}
					}
					if (is_berserked(found->second))
					{
						const std::string berserked_label(lang::get("world.status.berserked_subtitle"));
						draw_line(berserked_label, plate_font.measure_text(berserked_label), faction_y,
						          ui_colors::subtitle_default_gold);
						faction_y += scaled_line;
					}
					for (const subtitle_plate_line& line : subtitles.lines)
					{
						draw_line(line.text, line.width, faction_y, line.tint);
						faction_y += scaled_line;
					}

					// The last line, the allegiance: under `disguises_factions` 1999's grey "(Unknown)" (Game.cpp:29124),
					// which is the whole of Confusion. The text comes from one helper; only the colour is decided here.
					const std::string allegiance = plate_allegiance_of(subject, subject_is_player);
					if (illusion_disguises_factions())
					{
						draw_line(allegiance, plate_font.measure_text(allegiance), faction_y, ui_colors::nameplate_unknown);
					}
					else
					{
						// The honest line follows the faction, not the keeper rule: a shopkeeper reads neutral blue.
						game::combatant_identity target_identity = displayed;
						target_identity.invulnerable = false;
						const game::relationship rel =
							game::compute_relationship(identity_of(m_player, true), target_identity);
						const color faction_color = rel == game::relationship::enemy      ? ui_colors::nameplate_enemy
						                            : rel == game::relationship::friendly ? ui_colors::nameplate_friendly
						                                                                  : ui_colors::nameplate_neutral;
						draw_line(allegiance, plate_font.measure_text(allegiance), faction_y, faction_color);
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
				damage_number_style(number.pool != readout_pool::none ? number.style_amount : number.amount,
				                    !number.label.empty(), number.splash);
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
			// heal (HP gain) reads green "+N"; damage reads "-N pts".
			const std::string text = !number.label.empty()
			                             ? number.label
			                             : readout_text_of(number.amount, number.is_heal, number.pool);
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
				number.pool != readout_pool::none
					? progress_readout_color(number.pool)
					: (number.is_heal ? ui_colors::heal_number
					                  : (!number.label.empty() ? spell_word_color
					                                           : (number.from_spell ? ui_colors::element_color(number.element)
					                                                                : ui_colors::damage_number)));
			const color fill{base_col.r, base_col.g, base_col.b, alpha};
			const color shadow = ui_colors::at_alpha(ui_colors::floating_number_shadow, static_cast<std::uint8_t>(alpha / 2));
			draw_font.draw_text_scaled_shadowed(target, text, draw_x, draw_y, draw_scale, fill, shadow);
		}
	}

	void in_game_screen::prewarm_damage_number_fonts()
	{
		// one amount per tier, each direct and splash: the same style and atlas lookup the draw makes
		const float world_scale = world_text_scale();
		for (const int amount : {damage_number_medium_threshold - 1, damage_number_medium_threshold,
		                         damage_number_big_threshold})
		{
			for (const bool splash : {false, true})
			{
				const readout_style style = damage_number_style(amount, false, splash);
				static_cast<void>(m_context.fonts.at(style.face, style.base->get_pixel_height(),
				                                     static_cast<float>(style.scale) * world_scale));
			}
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

	void in_game_screen::spawn_progress_readout(readout_pool pool, int amount)
	{
		if (amount <= 0 || pool == readout_pool::none)
		{
			return;
		}
		const bool is_experience = pool == readout_pool::experience;
		const double merge_seconds = is_experience ? experience_readout_merge_seconds : pool_readout_merge_seconds;
		const std::uint32_t anchor_id = m_player.id();
		const readout_column column = is_experience ? readout_column::right : readout_column::left;

		// A gain inside the merge window joins the live figure: one rising number, its width re-measured.
		damage_number* live = nullptr;
		for (damage_number& candidate : m_damage_numbers)
		{
			if (candidate.pool == pool && candidate.anchor_id == anchor_id && candidate.age_seconds < merge_seconds)
			{
				live = &candidate;
				break;
			}
		}
		if (live != nullptr)
		{
			live->amount += amount;
		}
		else
		{
			damage_number number;
			number.amount = amount;
			const world_point foot = entity_render_center(m_player, 0.0, tile_pixels);
			number.world_x = foot.x;
			number.world_y = foot.y;
			number.is_heal = pool == readout_pool::health;
			number.pool = pool;
			number.style_amount = amount; // the face and size are fixed here; a merge never re-tiers the figure
			number.anchor_id = anchor_id;
			number.splash = true;
			number.column = column;
			// the slot is searched before the push, so the new figure never collides with itself
			number.height = damage_number_height(amount, false, true);
			number.stack_offset = next_damage_stack_offset(anchor_id, column, number.height);
			m_damage_numbers.push_back(number);
			live = &m_damage_numbers.back();
		}

		// Height and slot stay as spawned (the style is fixed, so neighbours above never overlap); a wider figure
		// is re-measured and its centre pushed outward, so its inner edge stays at the same distance from the centre.
		const std::string text = readout_text_of(live->amount, live->is_heal, pool);
		const readout_style style = damage_number_style(live->style_amount, false, true);
		const readout_style centre_style =
			damage_number_style(damage_number_centre_reference_amount, false, false);
		const float centre_half = damage_number_half_width(
			damage_readout_text(damage_number_centre_reference_amount, false), centre_style);
		live->side_offset = centre_half + static_cast<float>(damage_number_splash_side_gap_pixels)
		                    + damage_number_half_width(text, style);
#ifdef DEF_CLAUDE_TESTING
		const damage_number& journaled = *live;
		journal_record(journal_channel::visual_damage, "damage_number", [&](journal_fields& fields)
		{
			fields.add("amount", journaled.amount)
				.add("heal", journaled.is_heal)
				.add("x", journaled.world_x)
				.add("y", journaled.world_y)
				.add("anchor", anchor_id)
				.add("height", journaled.height)
				.add("splash", true)
				.add("pool", pool == readout_pool::health    ? "health"
				             : pool == readout_pool::mana    ? "mana"
				             : pool == readout_pool::stamina ? "stamina"
				                                             : "experience")
				.add("column", is_experience ? "right" : "left")
				.add("side_offset", journaled.side_offset);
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

	in_game_screen::plate_heading in_game_screen::plate_heading_of(const remote_entity& remote) const
	{
		if (!remote.is_creature)
		{
			// The masked name delivers the spell (legacy world 0106 `masks_identity`; 1999 wrote "?????", Game.cpp:29232).
			if (illusion_masks_identity())
			{
				return {std::string(lang::get("world.nameplate_masked")), {}};
			}
			return {remote.display_name, {}};
		}
		// A creature: name and title from one internal-name lookup; a missing name key shows the raw internal name,
		// a missing role key no title line.
		namespace loc = hb::shared::game::localization;
		const std::string internal = creature_internal_of(remote);
		if (internal.empty())
		{
			return {};
		}
		const content_localization& strings = m_context.content.localization();
		plate_heading heading{strings.resolve(loc::ns_creature, internal, loc::field_name, internal),
		                      strings.resolve(loc::ns_creature, internal, loc::field_role, {})};
		if (remote.summoned && !remote.summoner_name.empty())
		{
			heading.name = lang::format("world.summon.owned_name", {remote.summoner_name, heading.name});
		}
		return heading;
	}

	std::string in_game_screen::creature_internal_of(const remote_entity& remote) const
	{
		if (!remote.is_creature)
		{
			return {};
		}
		// the template id first, then the registry art name
		if (const hb::shared::net::creature_cache_row* tmpl = m_context.content.creature_of(remote.creature_id))
		{
			return tmpl->internal_name;
		}
		if (remote.sim != nullptr)
		{
			if (const game::entity_entry* registered = m_context.entity_registry.entry_of(remote.sim->display_id()))
			{
				return registered->internal_name;
			}
		}
		return {};
	}

	std::string in_game_screen::titled_creature_name(const std::string& internal) const
	{
		namespace loc = hb::shared::game::localization;
		const content_localization& strings = m_context.content.localization();
		std::string name = strings.resolve(loc::ns_creature, internal, loc::field_name, internal);
		const std::string role = strings.resolve(loc::ns_creature, internal, loc::field_role, {});
		if (role.empty())
		{
			return name;
		}
		return lang::format("world.creature_titled_name", {name, role});
	}

	bool in_game_screen::is_berserked(const remote_entity& remote) const
	{
		for (const hb::shared::net::active_status_entry& live : remote.statuses)
		{
			const hb::shared::net::status_effect_cache_row* row = m_context.content.status_effect_of(live.status_effect_id);
			if (row != nullptr && (row->internal_name == berserk_status_name || row->internal_name == berserk_aura_status_name))
			{
				return true;
			}
		}
		return false;
	}

	void in_game_screen::handle_jail_status(const hb::shared::net::message& incoming)
	{
		const auto status = hb::shared::net::jail_status::deserialize(incoming);
		if (!status.has_value())
		{
			return;
		}
		// each message resyncs the local clock; 0 = released
		m_jail_seconds_left = static_cast<double>(status->remaining_seconds);
		m_jail_releasing = status->phase == hb::shared::net::jail_status::phase_releasing;
		m_jail_label_text.clear(); // the phase picks the lang key, so rebuild the plate text
		// the server sends world_warp then jail_status in one tick: while the fade-out runs the map is swapped only at
		// its midpoint (apply_warp), so the countdown belongs to the map being warped into
		m_jail_map_id = m_warp_fade == warp_fade::out ? m_pending_warp.map_id : m_map_id;
	}

	void in_game_screen::update_jail_timer(double step_seconds)
	{
		if (m_jail_seconds_left <= 0.0)
		{
			return;
		}
		// leaving the jail map hides it even if the release message lags
		// (not mid fade-out: the old map is still current until apply_warp swaps in the jail map)
		if (m_warp_fade != warp_fade::out && m_map_id != m_jail_map_id)
		{
			m_jail_seconds_left = 0.0;
			return;
		}
		m_jail_seconds_left = std::max(0.0, m_jail_seconds_left - step_seconds);
	}

	void in_game_screen::draw_jail_timer(renderer& target, double extra_seconds)
	{
		if (m_jail_seconds_left <= 0.0 || m_player_dead)
		{
			return;
		}
		// whole seconds rounded up, so a live sentence never reads 0:00
		const auto whole = static_cast<std::int64_t>(std::ceil(m_jail_seconds_left));
		const float world_scale = world_text_scale();
		font& face = world_label_font(world_scale);
		if (m_jail_label_text.empty() || whole != m_jail_label_seconds || world_scale != m_jail_label_scale)
		{
			constexpr std::int64_t seconds_per_minute = 60;
			const std::int64_t minutes = whole / seconds_per_minute;
			const std::int64_t seconds = whole % seconds_per_minute;
			if (m_jail_releasing)
			{
				m_jail_label_text = lang::format("world.jail.release", {std::to_string(whole)});
			}
			else
			{
				m_jail_label_text =
					lang::format("world.jail.timer", {std::to_string(minutes), std::format("{:02}", seconds)});
			}
			m_jail_label_seconds = whole;
			m_jail_label_scale = world_scale;
			m_jail_label_width = static_cast<float>(face.measure_text(m_jail_label_text)) * world_scale;
		}
		float center_x = 0.0f;
		float foot_y = 0.0f;
		entity_overlay_anchor(m_player, extra_seconds, center_x, foot_y);
		const float head_y = foot_y + static_cast<float>(m_hitmask.silhouette_top(m_player, true));
		const world_label_style style = world_label_style_at(world_scale, ui_colors::ground_label_plate);
		const float text_h = static_cast<float>(face.get_line_height()) * world_scale;
		const float height = text_h + style.pad_y * 2.0f;
		const float bottom = head_y - jail_timer_gap_px * world_scale;
		const world_label_box box = world_label_box_at(center_x, bottom - height, m_jail_label_width, text_h, style);
		draw_world_label(target, face, m_jail_label_text, box, style);
	}

	std::string in_game_screen::plate_summon_countdown_of(const remote_entity& remote)
	{
		if (!remote.summon_timed || remote.dead)
		{
			return {};
		}
		const auto left = std::chrono::duration_cast<std::chrono::seconds>(remote.summon_expires_at -
		                                                                   std::chrono::steady_clock::now());
		if (left.count() <= 0)
		{
			return {};
		}
		constexpr std::int64_t seconds_per_minute = 60;
		const std::int64_t minutes = left.count() / seconds_per_minute;
		const std::int64_t seconds = left.count() % seconds_per_minute;
		return lang::format("world.summon.remaining", {std::to_string(minutes), std::format("{:02}", seconds)});
	}

	color in_game_screen::subtitle_tint_of(const hb::shared::net::subtitle_line& line)
	{
		if (line.has_colour == 0)
		{
			return ui_colors::subtitle_default_gold;
		}
		return color{line.r, line.g, line.b, ui_colors::subtitle_default_gold.a};
	}

	subtitle_plate& in_game_screen::subtitle_plate_of(const remote_entity& remote) const
	{
		subtitle_plate& plate = remote.subtitle_view;
		// the plate reads the script strings alone, so only their push re-resolves it (HB-0395)
		const std::uint64_t generation =
			m_context.content.generation_of({hb::shared::net::cache_resource::script_strings});
		if (!plate.stale && plate.content_generation == generation)
		{
			return plate;
		}
		plate.lines.clear();
		for (std::size_t slot = 0; slot < remote.subtitles.size(); ++slot)
		{
			const hb::shared::net::subtitle_line& line = remote.subtitles[slot];
			// id 0 is no line; an id the cache lacks draws nothing (the server pushes the string before the id)
			const std::string* text = line.subtitle_id != 0 ? m_context.content.script_string_of(line.subtitle_id)
			                                                : nullptr;
			if (text == nullptr || text->empty())
			{
				continue;
			}
			subtitle_plate_line drawn;
			drawn.slot = static_cast<std::uint8_t>(slot);
			drawn.subtitle_id = line.subtitle_id;
			drawn.text = *text;
			drawn.tint = subtitle_tint_of(line);
			plate.lines.push_back(std::move(drawn));
		}
		plate.stale = false;
		plate.content_generation = generation;
		plate.measured_scale = 0.0f; // the text may have changed: measure again before the next draw
		return plate;
	}

	void in_game_screen::measure_subtitle_plate(subtitle_plate& plate, const font& plate_font, float plate_scale)
	{
		if (plate.measured_scale == plate_scale)
		{
			return;
		}
		for (subtitle_plate_line& line : plate.lines)
		{
			line.width = plate_font.measure_text(line.text);
		}
		plate.measured_scale = plate_scale;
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
} // namespace hb::client
