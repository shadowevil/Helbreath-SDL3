#include "in_game_screen.h"

#include "content_cache.h"
#include "item_text.h"
#include "keybindings.h"
#include "lang.h"
#include "water_bake.h" // field_far_bank: a shore reading with no baked field under it

#include "shared/game/attack_reach.h"
#include "shared/game/profession.h" // profession_fishing_id
#include "shared/net/protocol.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <array>
#include <limits>
#include <string>
#include <string_view>

// The in-game screen's fishing (HB-0715, plans/completed/fishing_profession.md sect. 1 and 6): using the rod arms a cast; a
// left click on open water in reach casts; the bobber, drawn by fishing_bobber, is struck by a click on it or by the
// strike key. The server alone decides every catch: this side shows its fishing_state and other players' bobbers.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace net = hb::shared::net;

	bool in_game_screen::fishing_held_by_window()
	{
		return m_item_use_state == item_use_state::using_station || m_object_window_id != 0 || m_npc_bar.active()
		       || m_dialogs.is_open(dialog_id::shop);
	}

	void in_game_screen::begin_fishing(const panel_item& rod)
	{
		if (m_player_dead || !m_networked)
		{
			return;
		}
		// the server drops a cast under a window or a conversation, so the rod is never armed there
		if (fishing_held_by_window())
		{
			show_local_notice("feed.fishing_close_window", status_kind::warning);
			return;
		}
		cancel_dye_target();          // one pick at a time
		cancel_placing_object(false);
		m_fishing_rod_row_id = rod.row_id;
		m_item_use_state = item_use_state::fishing;
		m_status_feed.push(status_kind::info, "feed.fishing_aim_hint",
		                   {item_text::display_name(m_context.content, rod.name)});
	}

	void in_game_screen::end_fishing(bool announce)
	{
		// the rod counts as armed by its row_id too: a station window takes over the use state without asking us
		if (m_item_use_state != item_use_state::fishing && m_fishing_rod_row_id == 0)
		{
			return;
		}
		if (m_bobbers.own_out() && m_networked)
		{
			m_connection.queue(net::fishing_cancel_request{}.serialize()); // the answer reels the bobber in
		}
		if (m_item_use_state == item_use_state::fishing)
		{
			m_item_use_state = item_use_state::none;
		}
		m_fishing_rod_row_id = 0;
		if (announce)
		{
			show_local_notice("feed.fishing_stopped", status_kind::info);
		}
	}

	in_game_screen::fishing_verdict in_game_screen::fishing_check(double world_x, double world_y) const
	{
		fishing_verdict verdict;
		verdict.world_x = static_cast<float>(world_x);
		verdict.world_y = static_cast<float>(world_y);
		const int tile_x = static_cast<int>(std::floor(world_x / tile_pixels));
		const int tile_y = static_cast<int>(std::floor(world_y / tile_pixels));
		if (!m_map.in_bounds(tile_x, tile_y) || !m_map.is_water(tile_x, tile_y))
		{
			verdict.refusal = net::notice_code::fishing_not_water;
			return verdict;
		}
		if (!game::within_attack_reach(tile_x - m_player.tile_x(), tile_y - m_player.tile_y()))
		{
			verdict.refusal = net::notice_code::fishing_out_of_range;
			return verdict;
		}
		// open water only, 8 px from the bank: cosmetics the server leaves to us. With the animated water off, or a
		// field not baked under the point (it reads the far bank), the water flag alone decides.
		if (m_water.is_loaded())
		{
			const float shore = m_water.shore_px_at(verdict.world_x, verdict.world_y);
			if (shore > static_cast<float>(water_bake::field_far_bank) && shore < fishing_open_water_px)
			{
				verdict.refusal = net::notice_code::fishing_not_water;
			}
		}
		return verdict;
	}

	void in_game_screen::send_fishing_cast(const fishing_verdict& verdict)
	{
		net::fishing_cast_request request;
		request.rod_row_id = m_fishing_rod_row_id;
		request.x = static_cast<std::int16_t>(std::lround(verdict.world_x));
		request.y = static_cast<std::int16_t>(std::lround(verdict.world_y));
		m_connection.queue(request.serialize());
		// a profession_not_learned refusal names the profession the last strike or cast needed
		m_last_strike_profession_id = static_cast<std::uint16_t>(game::profession_fishing_id);
		if (m_bobbers.own_out() || m_fishing_cast_pending > 0.0)
		{
			quiet_next_fishing_cancel(); // the line this cast replaces answers a cancel that is not news
		}
		m_fishing_cast_pending = fishing_cancel_quiet_seconds;
	}

	void in_game_screen::strike_fishing()
	{
		if (!m_bobbers.own_out() || m_fishing_struck || !m_networked)
		{
			return;
		}
		m_fishing_struck = true;
		net::fishing_strike_request request;
		request.event_seq = m_fishing_seq;
		m_connection.queue(request.serialize());
		m_context.audio.play(sound_bindings::event("button_click")); // 1999's strike: the Try Now click, E14
	}

	bool in_game_screen::handle_fishing_event(const event& incoming)
	{
		const bool escape = incoming.type == event_type::key_down && incoming.key == key_code::escape && !typing();
		const bool right_click = incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::right;
		if (escape || right_click)
		{
			end_fishing(true);
			return true;
		}
		// the strike key strikes on its press, not its release: the pull window is short
		if (incoming.type == event_type::key_down && !incoming.repeat && !typing()
		    && combo_of_event(incoming) == m_context.game.hotkeys.combo_of(input_action::fishing_strike)
		    && m_bobbers.own_out())
		{
			strike_fishing();
			return true;
		}
		if (incoming.type != event_type::mouse_button_down || incoming.button != mouse_button::left)
		{
			return false;
		}
		// the HUD and the windows keep their own clicks; only the world casts
		if (m_dialogs.point_over_any_open_window(m_context) || hud_scale_rect(hud_bar_rect()).contains(incoming.x, incoming.y))
		{
			return false;
		}
		const world_point at = world_at_screen(incoming.x, incoming.y);
		if (m_bobbers.own_hit(static_cast<float>(at.x), static_cast<float>(at.y)))
		{
			strike_fishing();
			return true;
		}
		// a land click is ignored (user, 2026-10-22): the rod stays armed; only Esc or right-click end it
		const game::tile_coord tile = tile_at_screen(incoming.x, incoming.y);
		if (!m_map.in_bounds(tile.x, tile.y) || !m_map.is_water(tile.x, tile.y))
		{
			return true;
		}
		const fishing_verdict verdict = fishing_check(at.x, at.y);
		if (verdict.refusal != net::notice_code::none)
		{
			show_notice(verdict.refusal); // water out of reach, or too near the bank
			return true;
		}
		send_fishing_cast(verdict);
		return true;
	}

	void in_game_screen::handle_fishing_state(const net::message& incoming)
	{
		const auto state = net::fishing_state::deserialize(incoming);
		if (!state.has_value())
		{
			return;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_fishing_state(*state);
#endif
		m_fishing_seq = state->event_seq;
		const bool lure_on = m_context.graphics.ambient_fish;
		switch (state->state)
		{
		case net::fishing_line_state::accepted:
			m_bobbers.own_cast(static_cast<float>(state->x), static_cast<float>(state->y));
			m_context.audio.play(sound_bindings::event("fishing_cast_splash"), state->x, state->y, m_player.id());
			m_fishing_struck = false;
			m_fishing_cast_pending = 0.0; // the replacing line is in: a later cancel is news again
			m_fishing_cancel_quiet = 0.0;
			if (lure_on)
			{
				m_fish.lure_to(static_cast<float>(state->x), static_cast<float>(state->y), fishing_lure_radius_px);
			}
			break;
		case net::fishing_line_state::nibble:
			m_bobbers.own_nibble();
			m_fish.lure_bite();
#ifdef DEF_CLAUDE_TESTING
			if (m_fishing_auto == fishing_auto::nibble)
			{
				m_fishing_auto = fishing_auto::off;
				m_fishing_auto_left = m_fishing_auto_delay;
			}
#endif
			break;
		case net::fishing_line_state::pull:
			m_bobbers.own_pull(static_cast<double>(state->window_ms) / hb::shared::units::milliseconds_per_second);
			m_fish.lure_bite();
#ifdef DEF_CLAUDE_TESTING
			if (m_fishing_auto == fishing_auto::pull)
			{
				m_fishing_auto = fishing_auto::off;
				m_fishing_auto_left = m_fishing_auto_delay;
			}
#endif
			break;
		case net::fishing_line_state::caught:
		{
			m_bobbers.own_reel_in();
			m_fish.lure_caught();
			const net::item_cache_row* fish =
				state->item_id <= std::numeric_limits<std::uint16_t>::max()
					? m_context.content.item_of(static_cast<std::uint16_t>(state->item_id))
					: nullptr;
			// raw id when the cache has no row yet: a visible fallback, never a blank
			const std::string name = fish != nullptr ? item_text::display_name(m_context.content, fish->item_name)
			                                         : std::to_string(state->item_id);
			m_status_feed.push(status_kind::loot, "feed.fishing_caught", {name});
			// 1999's DEF_NOTIFY_FISHSUCCESS: the shared result (E23) and fishing's own sting (E17)
			play_profession_result(true);
			m_context.audio.play(sound_bindings::event("fishing_success"));
			break;
		}
		case net::fishing_line_state::lost:
			m_bobbers.own_reel_in();
			m_fish.lure_release();
			show_local_notice(state->reason == net::fishing_end_reason::spooked    ? "feed.fishing_spooked"
			                  : state->reason == net::fishing_end_reason::bag_full ? "feed.fishing_bag_full"
			                                                                       : "feed.fishing_missed",
			                  status_kind::warning);
			play_profession_result(false); // 1999's DEF_NOTIFY_FISHFAIL, E24: spooked or missed
			break;
		case net::fishing_line_state::cancelled: // 1999 played nothing on a cancel
			m_bobbers.own_reel_in();
			m_fish.lure_release();
			// a recast's cancel, a death's and our own reel-in are not news; anything else interrupted the line. The
			// quiet covers one cancel only
			if (state->reason == net::fishing_end_reason::interrupted && m_fishing_cancel_quiet <= 0.0)
			{
				m_fishing_interrupt_hold = fishing_interrupt_hold_seconds; // shown by update_fishing unless death follows
			}
			m_fishing_cancel_quiet = 0.0;
			break;
		default:
			return; // an unknown state: the enums pass unchecked on the wire
		}
		// the line's result splashes at the bobber, beside the result sounds; a cancel is silent (HB-0729)
		if (state->state == net::fishing_line_state::caught || state->state == net::fishing_line_state::lost)
		{
			m_context.audio.play(sound_bindings::event("fishing_cast_splash"), state->x, state->y, m_player.id());
		}
		const bool ended = state->state == net::fishing_line_state::caught || state->state == net::fishing_line_state::lost
		                   || state->state == net::fishing_line_state::cancelled;
		if (ended)
		{
			m_fishing_last = *state;
			m_fishing_has_last = true;
		}
	}

	bool in_game_screen::is_fishing_refusal(net::notice_code code)
	{
		return code == net::notice_code::fishing_not_water || code == net::notice_code::fishing_out_of_range
		       || code == net::notice_code::fishing_bag_full || code == net::notice_code::profession_not_learned
		       || code == net::notice_code::profession_tool_required || code == net::notice_code::item_broken;
	}

	void in_game_screen::handle_fishing_bobbers(const net::message& incoming)
	{
		const auto bobbers = net::fishing_bobbers::deserialize(incoming);
		if (!bobbers.has_value())
		{
			return;
		}
		for (const net::fishing_bobber_entry& entry : bobbers->entries)
		{
			// a bobber only for a fisher we can see: an unknown owner is ignored, never given a bobber
			if (!m_remote_entities.contains(entry.owner_id))
			{
				continue;
			}
			const bool cast =
				m_bobbers.set_viewer(entry.owner_id, static_cast<float>(entry.x), static_cast<float>(entry.y), entry.state);
			if (cast)
			{
				// a positional one-shot: skipped out of hearing, capped per fisher
				m_context.audio.play(sound_bindings::event("fishing_cast_splash"), entry.x, entry.y, entry.owner_id);
			}
		}
	}

	void in_game_screen::update_fishing(double step_seconds)
	{
		m_fishing_cancel_quiet = std::max(0.0, m_fishing_cancel_quiet - step_seconds);
		m_fishing_cast_pending = std::max(0.0, m_fishing_cast_pending - step_seconds);
		if (m_fishing_interrupt_hold > 0.0)
		{
			m_fishing_interrupt_hold -= step_seconds;
			if (m_fishing_interrupt_hold <= 0.0 && !m_player_dead)
			{
				show_local_notice("feed.fishing_interrupted", status_kind::info);
			}
		}
		if (m_fishing_rod_row_id != 0)
		{
			// a window or a conversation that opened takes the rod out of the player's hands; so does the rod leaving
			if (m_item_use_state != item_use_state::fishing || fishing_held_by_window()
			    || find_owned_item_by_row_id(m_fishing_rod_row_id) == nullptr)
			{
				end_fishing(false);
			}
		}
		// a fisher who left our view takes the bobber along
		m_bobbers.keep_viewers_if([this](std::uint32_t owner_id) { return m_remote_entities.contains(owner_id); });
		m_bobbers.update(step_seconds);
#ifdef DEF_CLAUDE_TESTING
		if (m_fishing_auto_left >= 0.0)
		{
			m_fishing_auto_left -= step_seconds;
			if (m_fishing_auto_left < 0.0)
			{
				strike_fishing();
			}
		}
#endif
	}

	void in_game_screen::draw_fishing(renderer& target)
	{
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		// the aimed spot while armed with no line out: tinted as the cast would be answered
		if (m_item_use_state == item_use_state::fishing && !m_bobbers.own_out() && !m_player_dead
		    && !m_dialogs.point_over_any_open_window(m_context))
		{
			const world_point at = world_at_screen(m_context.mouse_x, m_context.mouse_y);
			const fishing_verdict verdict = fishing_check(at.x, at.y);
			const game::tile_coord tile = tile_at_screen(m_context.mouse_x, m_context.mouse_y);
			// over land there is nothing to aim at: no ring
			if (m_map.in_bounds(tile.x, tile.y) && m_map.is_water(tile.x, tile.y))
			{
				m_bobbers.draw_spot(target, verdict.world_x, verdict.world_y, origin_x, origin_y,
				                    verdict.refusal == net::notice_code::none);
			}
		}
		const rect view{-origin_x, -origin_y, m_camera.view_width(), m_camera.view_height()};
		m_bobbers.load(target, m_context.archives);
		m_bobbers.draw(target, origin_x, origin_y, view);
	}

	void in_game_screen::draw_fishing_label(renderer& target)
	{
		if (!m_bobbers.own_out() || m_player_dead)
		{
			return;
		}
		// Esc is the reserved cancel key (keybindings.h is_reserved_key), so its name comes from lang, not a binding
		const bool under = m_bobbers.own_under();
		const float world_scale = world_text_scale();
		font& face = world_label_font(world_scale);
		// a lookup, no allocation: a reloaded lang.json changes the text the label was built from
		const std::string_view source = lang::get(under ? "fishing.label_catch" : "fishing.label_cancel");
		if (m_fishing_label_text.empty() || under != m_fishing_label_under || world_scale != m_fishing_label_scale
		    || source != m_fishing_label_source)
		{
			const std::array<std::string_view, 1> cancel_key{lang::get("key.escape")};
			m_fishing_label_text = under ? std::string(source) : lang::fill(source, cancel_key);
			m_fishing_label_source = std::string(source);
			m_fishing_label_under = under;
			m_fishing_label_scale = world_scale;
			m_fishing_label_width = static_cast<float>(face.measure_text(m_fishing_label_text)) * world_scale;
		}
		const std::string& text = m_fishing_label_text;
		const world_label_style style = world_label_style_at(world_scale, ui_colors::ground_label_plate);
		const float text_h = static_cast<float>(face.get_line_height()) * world_scale;
		const label_point anchor = world_label_anchor(static_cast<int>(std::lround(m_bobbers.own_x())),
		                                              static_cast<int>(std::lround(m_bobbers.own_top_y())));
		const float bottom = anchor.y - fishing_label_gap_px * world_scale;
		const float height = text_h + style.pad_y * 2.0f;
		const world_label_box box = world_label_box_at(anchor.x, bottom - height, m_fishing_label_width, text_h, style);
		draw_world_label(target, face, text, box, style);
	}
}
