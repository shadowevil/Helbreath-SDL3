#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "dialogs.h"
#include "sprite.h"

#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

// The in-game screen's game objects: picking, footprints, object use and the object window.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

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
			const object_art_ref art_ref = object_art_of(object.display_id);
			const hb::shared::sprite_sheet::sprite_frame frame = art_ref.art->get_frame(art_ref.frame);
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
		note_path_footprint_changed(object);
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
		note_path_footprint_changed(object);
#ifdef DEF_CLAUDE_TESTING
		journal_object_footprint("object_footprint_cleared", object_id, object, change);
#endif
		object.footprint.clear();
	}

	void in_game_screen::clear_map_objects()
	{
		game::clear_object_footprints(m_map);
		for (const auto& entry : m_map_objects)
		{
			note_path_footprint_changed(entry.second);
		}
		m_map_objects.clear();
	}

	void in_game_screen::refresh_object_footprints()
	{
		m_footprint_cache_generation =
			m_context.content.generation_of({hb::shared::net::cache_resource::object_footprints});
		// the walk-behind columns derive from the same rows (HB-0341): re-derived on next sight
		m_object_depth_columns.clear();
		m_walk_behind_occluders.clear();
		game::clear_object_footprints(m_map);
		for (auto& [object_id, object] : m_map_objects)
		{
			note_path_footprint_changed(object); // already lifted wholesale above
			object.footprint.clear();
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

	void in_game_screen::end_held_move()
	{
		m_left_held = false;
		m_mouse_held = false;
		m_right_held = false;
		m_pickup_held = false;
		m_tap_ring_owed = false;
		m_attack_target_id = 0;
		m_path.clear();
		m_path_index = 0;
		// intent only: an in-flight step slides to its tile; the goal stays so advance_along_path's arrival
		// branch settles the pose once that slide ends (it clears the goal itself)
		m_has_move_goal = m_has_move_goal && m_player.is_moving();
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
		end_held_move(); // the window may eat the mouse-up: no held move outlives its opening (HB-0576)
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
		m_dialogs.close_by_id(dialog_id::mailbox);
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
		m_dialogs.close_by_id(dialog_id::mailbox);
	}

	std::unique_ptr<dialog> in_game_screen::make_mailbox_dialog()
	{
		// the sender icons load with the window, not only with the HUD icon (which shows only while mail waits)
		m_mail_icons.load(m_context.target, m_context.archives, m_context.resampler);
		return std::make_unique<mailbox_dialog>(m_mail, m_mail_icons, [this]() { send_object_dialog_close_request(); });
	}

#ifdef DEF_CLAUDE_TESTING
	std::string_view in_game_screen::object_end_reason_name(std::uint8_t reason)
	{
		using end_reason = hb::shared::net::object_dialog_end_reason;
		switch (static_cast<end_reason>(reason))
		{
		case end_reason::closed:
			return "closed";
		case end_reason::out_of_range:
			return "out_of_range";
		case end_reason::object_gone:
			return "object_gone";
		case end_reason::superseded:
			return "superseded";
		case end_reason::player_state:
			return "player_state";
		default:
			return "unknown";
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
} // namespace hb::client
