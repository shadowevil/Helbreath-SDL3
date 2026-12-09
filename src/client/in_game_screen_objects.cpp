#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "dialogs.h"
#include "entity_hitmask.h" // hitmask_alpha_solid_threshold: objects and entities share one solid cut
#include "sprite.h"
#include "ui_colors.h" // object_hover_brighten

#include "shared/game/profession.h" // profession_mining_id
#include "shared/game/tile_flags.h"
#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The in-game screen's game objects: picking, footprints, object use and the object window.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

	std::uint32_t in_game_screen::object_at(int ui_x, int ui_y, object_pick_filter filter) const
	{
		return topmost_object_at(m_map_objects, ui_x, ui_y, filter);
	}

	std::uint32_t in_game_screen::topmost_object_at(const std::unordered_map<std::uint32_t, map_object>& objects,
	                                                int ui_x, int ui_y, object_pick_filter filter) const
	{
		// the same UI -> world mapping the click-to-move picker uses
		m_context.target.map_ui_to_world(ui_x, ui_y, ui_x, ui_y);
		const double world_x = m_camera.to_world_x(static_cast<int>(std::lround(ui_x * m_camera_zoom)));
		const double world_y = m_camera.to_world_y(static_cast<int>(std::lround(ui_y * m_camera_zoom)));
		std::uint32_t best = 0;
		int best_tile_y = 0;
		int best_tile_x = 0;
		bool best_ground = false; // HB-0803: a ground-layer object draws under every sorted one, so any of those wins
		for (const auto& [object_id, object] : objects)
		{
			if (filter == object_pick_filter::interactive && object_interaction(object_id) == nullptr)
			{
				continue;
			}
			// the art rect the object is drawn with: anchor tile + the frame's own pivot
			const object_art_ref art_ref = object_art_of(object.display_id, object.is_stump());
			const hb::shared::sprite_sheet::sprite_frame frame = art_ref.art->get_frame(art_ref.frame);
			const double art_left = object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x;
			const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
			if (world_x < art_left || world_x >= art_left + frame.width || world_y < art_top
			    || world_y >= art_top + frame.height)
			{
				continue;
			}
			// HB-0648/HB-0750: a strike node (a tree too) takes the pointer only on its opaque pixels,
			// so open ground past a trunk still moves (one lookup, rect-gated above)
			if (art_ref.shadows != nullptr && (is_strike_node(object) || filter == object_pick_filter::opaque))
			{
				const std::size_t frame_now = object_frame_now(object, art_ref, m_ambient_life_seconds);
				const int frame_x = static_cast<int>(std::floor(world_x - art_left));
				const int frame_y = static_cast<int>(std::floor(world_y - art_top));
				if (art_ref.shadows->alpha_at(art_ref.sheet, frame_now, frame_x, frame_y) <= hitmask_alpha_solid_threshold)
				{
					continue;
				}
			}
			// the topmost hit = the one drawn LAST (the sorted layer over the ground one, then greater tile y, then
			// greater tile x)
			const bool ground = object_draw_layers::is_ground(object.display_id);
			const bool same_layer = ground == best_ground;
			if (best == 0 || (best_ground && !ground)
			    || (same_layer && (object.tile_y > best_tile_y
			                       || (object.tile_y == best_tile_y && object.tile_x > best_tile_x))))
			{
				best = object_id;
				best_tile_y = object.tile_y;
				best_tile_x = object.tile_x;
				best_ground = ground;
			}
		}
		return best;
	}

	std::span<const game::footprint_offset> in_game_screen::type_footprint(std::uint32_t gameobject_id) const
	{
		return m_context.content.object_footprint_of(gameobject_id);
	}

	std::span<const game::footprint_offset> in_game_screen::object_footprint(const map_object& object) const
	{
#ifdef DEF_CLAUDE_TESTING
		return display_footprint(object.display_id, object.gameobject_id); // HB-0806: the art's footprint, every object
#else
		return type_footprint(object.gameobject_id);
#endif
	}

#ifdef DEF_CLAUDE_TESTING
	std::span<const game::footprint_offset> in_game_screen::display_footprint(std::uint16_t display_id,
	                                                                          std::uint32_t type) const
	{
		if (const footprint_override* edited = m_display_footprints.find(display_id))
		{
			return edited->tiles; // the art's own edited footprint comes before the type's
		}
		if (type == 0)
		{
			return {};
		}
		return type_footprint(type);
	}
#endif

	void in_game_screen::block_object_tiles([[maybe_unused]] std::uint32_t object_id, map_object& object)
	{
		m_snow_banks_dirty = true; // HB-0905: the object's drift bank follows its footprint
		if (object.depleted && !object.felled)
		{
			return; // HB-0645: a depleted node fading out blocks nothing (a footprint refresh must not restore it)
		}
		// HB-0750: a felled tree keeps its tiles blocked through its fade and as a stump (user: the tile stays blocked)
		const std::span<const game::footprint_offset> tiles = object_footprint(object);
		object.footprint.assign(tiles.begin(), tiles.end());
		if (object.footprint.empty())
		{
			return; // the type blocks nothing, or the cache has not arrived (refresh_object_footprints catches up)
		}
		[[maybe_unused]] const game::footprint_change change =
			game::apply_object_footprint(m_map, object.tile_x, object.tile_y, object.footprint);
		note_path_footprint_changed(object);
#ifdef DEF_CLAUDE_TESTING
		apply_blocked_overrides(false); // HB-0754: a footprint tile refuses a blocked edit
		journal_object_footprint("object_footprint_set", object_id, object, change);
#endif
	}

	void in_game_screen::unblock_object_tiles([[maybe_unused]] std::uint32_t object_id, map_object& object)
	{
		m_snow_banks_dirty = true; // HB-0905: and leaves with it
		if (object.footprint.empty())
		{
			return;
		}
		[[maybe_unused]] const game::footprint_change change =
			game::remove_object_footprint(m_map, object.tile_x, object.tile_y, object.footprint);
		note_path_footprint_changed(object);
#ifdef DEF_CLAUDE_TESTING
		apply_blocked_overrides(false); // HB-0754: a freed tile takes its edit again
		journal_object_footprint("object_footprint_cleared", object_id, object, change);
#endif
		object.footprint.clear();
	}

	void in_game_screen::clear_map_objects()
	{
		m_snow_banks_dirty = true; // HB-0905: no object, no drift bank
		game::clear_object_footprints(m_map);
		for (const auto& entry : m_map_objects)
		{
			note_path_footprint_changed(entry.second);
		}
		stop_object_loops(); // HB-0715: their sounds leave with them, and so does a cook at one
		hold_cooking_loop(false);
		m_map_objects.clear();
#ifdef DEF_CLAUDE_TESTING
		m_dev_object_ids.clear(); // HB-0802: the dev placements went too; the watch re-injects the next map's
		m_dev_injected_map.reset();
		m_dev_withheld_objects.clear(); // and the server objects it moved or removed (re-applied as they stream in)
		m_dev_moved_origins.clear();
		m_dev_moving_object = 0;
#endif
		m_placed_object_ids.clear();
		m_animating_objects.clear(); // HB-0645: their flashes and fades left with them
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

	void in_game_screen::apply_server_tile_flags()
	{
		m_tile_flag_cache_generation =
			m_context.content.generation_of({hb::shared::net::cache_resource::map_tile_flags});
		game::clear_tile_flags(m_map);
		if (m_map_id != 0) // an older server sends no id: the plane stays empty
		{
			for (const hb::shared::net::map_tile_flag_cache_row& row : m_context.content.map_tile_flags_of(m_map_id))
			{
				if (game::is_known_tile_flag_id(row.flag_id))
				{
					game::set_tile_flag(m_map, row.x, row.y, static_cast<game::tile_flag>(row.flag_id));
				}
			}
		}
#ifdef DEF_CLAUDE_TESTING
		apply_flag_overrides();
#endif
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
#ifdef DEF_CLAUDE_TESTING
		if (is_dev_object(object_id))
		{
			return nullptr; // HB-0802: a dev placement exists on this client alone; the server must never hear its id
		}
#endif
		const auto found = m_map_objects.find(object_id);
		if (found == m_map_objects.end() || found->second.depleted || found->second.felled)
		{
			return nullptr;
		}
		const hb::shared::net::gameobject_interaction_cache_row* row =
			m_context.content.gameobject_interaction_of(found->second.gameobject_id);
		// HB-0645: a strike node is interactive only with its tool equipped; otherwise the plain cursor, no target
		if (row != nullptr && row->action == static_cast<std::uint8_t>(game::gameobject_action::strike)
		    && !strike_tool_equipped(*row))
		{
			return nullptr;
		}
		// HB-0815: a herb is plain scenery until its profession is learned: no hover, no cursor, no click (A.6)
		if (row != nullptr && row->action == static_cast<std::uint8_t>(game::gameobject_action::gather)
		    && !profession_learned(row->action_kind))
		{
			return nullptr;
		}
		return row;
	}

	const hb::shared::net::gameobject_interaction_cache_row* in_game_screen::strike_row_of(const map_object& object) const
	{
		const hb::shared::net::gameobject_interaction_cache_row* row =
			m_context.content.gameobject_interaction_of(object.gameobject_id);
		return row != nullptr && row->action == static_cast<std::uint8_t>(game::gameobject_action::strike) ? row : nullptr;
	}

	bool in_game_screen::is_strike_node(const map_object& object) const
	{
		return strike_row_of(object) != nullptr;
	}

	bool in_game_screen::object_is_resource(const map_object& object) const
	{
		// HB-0750: a wood node (a tree) keeps its own see-through and hit-testing, not the rock behaviour
		const hb::shared::net::gameobject_interaction_cache_row* row = strike_row_of(object);
		return row != nullptr && row->action_kind != static_cast<std::uint8_t>(game::profession_wood_gathering_id);
	}

	const hb::shared::net::gameobject_interaction_cache_row* in_game_screen::resource_interaction(
		std::uint32_t object_id) const
	{
#ifdef DEF_CLAUDE_TESTING
		if (is_dev_object(object_id))
		{
			return nullptr; // HB-0802: never struck - the server has no such object
		}
#endif
		const auto found = m_map_objects.find(object_id);
		if (found == m_map_objects.end() || found->second.depleted || found->second.felled)
		{
			return nullptr;
		}
		const hb::shared::net::gameobject_interaction_cache_row* row =
			m_context.content.gameobject_interaction_of(found->second.gameobject_id);
		return row != nullptr && row->action == static_cast<std::uint8_t>(game::gameobject_action::strike) ? row
		                                                                                                     : nullptr;
	}

	std::uint32_t in_game_screen::interactive_object_past_self(int ui_x, int ui_y, bool self_on_sprite) const
	{
		const std::uint32_t object_id = object_at(ui_x, ui_y, object_pick_filter::interactive);
		if (self_on_sprite && resource_interaction(object_id) == nullptr)
		{
			return 0;
		}
		return object_id;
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

	int in_game_screen::object_cursor_frame(const hb::shared::net::gameobject_interaction_cache_row& row) const
	{
		// HB-0645: a strike node's kind is a profession id, not a cursor key; striking reads as an attack
		if (row.action == static_cast<std::uint8_t>(game::gameobject_action::strike))
		{
			// HB-0750: a tree shows the hatchet only with the tool equipped, else the plain pointer (user rule)
			if (row.action_kind == static_cast<std::uint8_t>(game::profession_wood_gathering_id))
			{
				return strike_tool_equipped(row) ? cursor_frame_hatchet : cursor_frame_default;
			}
			return cursor_frame_sword;
		}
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
		if (row->action == static_cast<std::uint8_t>(game::gameobject_action::strike))
		{
			begin_object_strike(object_id); // HB-0645: struck like a target, not used through a window
			return;
		}
		m_strike_object_id = 0;
		if (row->action == static_cast<std::uint8_t>(game::gameobject_action::station))
		{
			// a refusal notice (Cooking not learned) names the profession the station trains
			m_last_strike_profession_id = m_context.content.station_profession(row->action_kind);
		}
		else if (row->action == static_cast<std::uint8_t>(game::gameobject_action::gather))
		{
			// HB-0815: a too-low or not-learned refusal names Herbalism and the herb's skill
			m_last_strike_profession_id = row->action_kind;
			m_last_strike_required_skill = row->required_skill;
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
		const bool no_use_tile = reach > use_range && !nearest_use_tile(object, use_range, goal);
		if ((reach <= use_range || no_use_tile) && m_player.is_moving())
		{
			// HB-0820: mid-step (the tile is already predicted). Clearing the goal here stranded the run pose, as only
			// advance_along_path's arrival stands a step that has a goal; so the step lands and stands on this tile,
			// then update_pending_object_use sends the request from a standing body.
			m_path.clear();
			m_path_index = 0;
			m_move_goal = game::tile_coord{m_player.tile_x(), m_player.tile_y()};
			m_has_move_goal = true;
			set_pending_object_use(object_id, pending_use_step_landing);
			return;
		}
		if (reach <= use_range || no_use_tile)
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

	bool in_game_screen::strike_tool_equipped(const hb::shared::net::gameobject_interaction_cache_row& row) const
	{
		for (const panel_item& piece : m_equipped_items)
		{
			if (piece.item_type == row.required_item_type && piece.item_sub_type == row.required_item_sub_type)
			{
				return true;
			}
		}
		return false;
	}

	int in_game_screen::object_shake_offset_px(const map_object& object) const
	{
		if (object.shake_seconds <= 0.0)
		{
			return 0;
		}
		const double elapsed = object_shake_seconds - object.shake_seconds;
		const double share = std::clamp(elapsed / object_shake_seconds, 0.0, 1.0);
		const std::size_t step = std::min(static_cast<std::size_t>(share * object_shake_steps_px.size()),
		                                  object_shake_steps_px.size() - 1);
		return object_shake_steps_px[step];
	}

	void in_game_screen::begin_object_strike(std::uint32_t object_id)
	{
		const hb::shared::net::gameobject_interaction_cache_row* row = object_interaction(object_id);
		if (m_player_dead || row == nullptr)
		{
			return;
		}
		// a strike replaces every other intent; the left button stays held so a held click keeps striking
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		m_pending_interact_id = 0;
		m_mouse_held = false;
		m_pickup_held = false;
		set_pending_object_use(0, pending_use_strike);
		m_strike_object_id = object_id;
		m_strike_walk_issued = false;
		m_strike_swung = false;
		m_last_strike_profession_id = row->action_kind;
		m_last_strike_required_skill = row->required_skill;
		update_object_strike();
	}

	void in_game_screen::update_object_strike()
	{
		if (m_strike_object_id == 0)
		{
			return;
		}
		const auto found = m_map_objects.find(m_strike_object_id);
		if (found == m_map_objects.end() || object_interaction(m_strike_object_id) == nullptr)
		{
			m_strike_object_id = 0; // gone, depleted, or the tool came off
			return;
		}
		const map_object& object = found->second;
		const int reach =
			game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(), object.tile_x, object.tile_y);
		if (reach <= game::resource_strike_range_tiles)
		{
			if (m_player.is_moving() || m_swing_busy_seconds > 0.0)
			{
				return; // the next swing waits for the step or the last swing to finish
			}
			m_path.clear();
			m_path_index = 0;
			m_has_move_goal = false;
			strike_object(m_strike_object_id, object);
			if (!m_left_held && !m_right_held)
			{
				m_strike_object_id = 0; // a click strikes once; a held button (either) keeps striking
			}
			return;
		}
		if (!m_strike_walk_issued)
		{
			game::tile_coord goal{};
			if (!nearest_use_tile(object, game::resource_strike_range_tiles, goal))
			{
				m_strike_object_id = 0; // nowhere beside it to stand
				return;
			}
			m_strike_walk_issued = true;
			m_repath_timer_seconds = 0.0;
			issue_move_to(goal.x, goal.y);
			return;
		}
		if (!m_player.is_moving() && m_path_index >= m_path.size() && !m_has_move_goal)
		{
			m_strike_object_id = 0; // walked as close as possible but still out of reach: give up
		}
	}

	std::string_view in_game_screen::strike_swing_event(std::uint8_t action_kind)
	{
		if (action_kind == static_cast<std::uint8_t>(game::profession_mining_id))
		{
			return "mining_hit";
		}
		if (action_kind == static_cast<std::uint8_t>(game::profession_wood_gathering_id))
		{
			return "wood_chop";
		}
		return {};
	}

	void in_game_screen::play_strike_swing(std::uint32_t object_id, const map_object& object, std::uint32_t swinger_id)
	{
		const auto* row = resource_interaction(object_id);
		const std::string_view event_name = row != nullptr ? strike_swing_event(row->action_kind) : std::string_view{};
		if (event_name.empty())
		{
			return;
		}
		// every swing sounds, hit or miss: one variant of the node's event, heard at the node, capped per swinger
		const double node_x = object.tile_x * tile_pixels + tile_pixels / 2.0;
		const double node_y = object.tile_y * tile_pixels + tile_pixels / 2.0;
		m_context.audio.play(sound_bindings::event_random(event_name), node_x, node_y, swinger_id);
	}

	void in_game_screen::strike_object(std::uint32_t object_id, const map_object& object)
	{
		// face the node's anchor and play the stance's swing, as a basic attack does (begin_attack)
		const game::direction face =
			game::direction_from_delta(object.tile_x - m_player.tile_x(), object.tile_y - m_player.tile_y());
		m_player.set_direction(static_cast<std::uint8_t>(face));
		// HB-0840 E.7: and never hastes one: the plain world swing, whatever an earlier swing was re-timed to
		m_own_swing_haste_pct = 0;
		m_own_swing_seconds = m_attack_swing_seconds;
		m_player.set_attack_swing_seconds(m_attack_swing_seconds);
		m_player.start_action(m_player.is_combat_stance() ? game::entity_action::attack_combat
		                                                  : game::entity_action::attack_peace);
		// HB-0775: a resource strike always swings full: the server never slows one (its floor, impact and move hold
		// run at full speed, and its attack_event carries swing_slow_pct 0)
		m_own_swing_slow_pct = 0;
		m_swing_busy_seconds = m_player.action_duration(m_player.action());
		m_strike_swung = true;
		if (m_player.is_combat_stance())
		{
			play_strike_swing(object_id, object, m_player.id()); // a peace-stance strike is refused by the server
		}
		if (m_networked)
		{
			send_attack_request(object_id, attack_type_basic, m_player.is_combat_stance() ? stance_combat : stance_peace);
		}
	}

	void in_game_screen::begin_object_depletion(std::uint32_t object_id, double delay_seconds)
	{
		const auto found = m_map_objects.find(object_id);
		// a stump (felled arrived before the killing blow's harm packet) must not turn back into a fading tree
		if (found == m_map_objects.end() || found->second.depleted || found->second.is_stump())
		{
			return;
		}
		found->second.depleted = true;
		found->second.depletion_seconds = delay_seconds + object_depletion_fade_seconds;
		track_animating_object(object_id);
		if (object_id == m_strike_object_id)
		{
			m_strike_object_id = 0;
		}
		if (object_id == m_pending_object_use_id)
		{
			set_pending_object_use(0, pending_use_object_gone);
		}
	}

	void in_game_screen::play_tree_fall(std::uint32_t object_id)
	{
		// once per felling: a depleted node is skipped, so a killing blow and the felled flag never both sound
		const auto found = m_map_objects.find(object_id);
		const auto* row = resource_interaction(object_id);
		if (found == m_map_objects.end() || found->second.depleted || row == nullptr
		    || row->action_kind != static_cast<std::uint8_t>(game::profession_wood_gathering_id))
		{
			return;
		}
		m_context.audio.play(sound_bindings::event_random("tree_fall"),
		                     found->second.tile_x * tile_pixels + tile_pixels / 2.0,
		                     found->second.tile_y * tile_pixels + tile_pixels / 2.0);
	}

	void in_game_screen::fell_object(std::uint32_t object_id, map_object& object)
	{
		play_tree_fall(object_id); // reads the strike row, so before the node counts as felled
		object.felled = true;
		begin_object_depletion(object_id, 0.0); // a node already fading from its killing blow keeps that fade
	}

	void in_game_screen::flash_struck_object(std::uint32_t object_id)
	{
		const auto found = m_map_objects.find(object_id);
		if (found == m_map_objects.end())
		{
			return;
		}
		found->second.hit_flash_seconds = object_hit_flash_seconds;
		track_animating_object(object_id);
	}

	void in_game_screen::land_object_impact(const pending_impact& impact)
	{
		const auto found = m_map_objects.find(impact.target_id);
		if (found == m_map_objects.end())
		{
			return; // streamed out before the blow landed
		}
		const map_object& object = found->second;
		if (impact.show_number)
		{
			const object_art_ref art_ref = object_art_of(object.display_id, object.is_stump());
			const hb::shared::sprite_sheet::sprite_frame frame = art_ref.art->get_frame(art_ref.frame);
			const double centre_x = object.tile_x * tile_pixels + tile_pixels / 2.0;
			const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
			spawn_damage_number(impact.target_id, impact.amount, centre_x, art_top);
		}
		flash_struck_object(impact.target_id);
		const hb::shared::net::gameobject_interaction_cache_row* row = resource_interaction(impact.target_id);
		if (row != nullptr && row->action_kind == static_cast<std::uint8_t>(game::profession_wood_gathering_id))
		{
			// a landed blow on a tree shakes it (harmless on the killing blow: a draw offset on a fading node)
			found->second.shake_seconds = object_shake_seconds;
		}
	}

	void in_game_screen::track_animating_object(std::uint32_t object_id)
	{
		if (std::ranges::find(m_animating_objects, object_id) == m_animating_objects.end())
		{
			m_animating_objects.push_back(object_id);
		}
	}

	std::uint8_t in_game_screen::object_alpha(const map_object& object) const
	{
		if (!object.depleted || object.depletion_seconds >= object_depletion_fade_seconds)
		{
			return opaque_alpha;
		}
		const double share = std::clamp(object.depletion_seconds / object_depletion_fade_seconds, 0.0, 1.0);
		return static_cast<std::uint8_t>(std::lround(share * channel_max_double));
	}

	void in_game_screen::update_object_depletion(double step_seconds)
	{
		// each node is listed once (track_animating_object); it leaves the list once idle or gone
		std::erase_if(m_animating_objects, [&](std::uint32_t object_id)
		{
			const auto found = m_map_objects.find(object_id);
			if (found == m_map_objects.end())
			{
				return true;
			}
			map_object& object = found->second;
			object.hit_flash_seconds = std::max(0.0, object.hit_flash_seconds - step_seconds);
			object.shake_seconds = std::max(0.0, object.shake_seconds - step_seconds);
			if (object.depleted)
			{
				object.depletion_seconds -= step_seconds;
				if (object.depletion_seconds <= 0.0 && object.felled)
				{
					// HB-0750: a felled tree's fade is over: the stump stays, tiles still blocked
					object.depleted = false;
					object.depletion_seconds = 0.0;
					object.hit_flash_seconds = 0.0;
					object.shake_seconds = 0.0;
					return true;
				}
				if (object.depletion_seconds <= 0.0)
				{
					unblock_object_tiles(object_id, object);
					m_map_objects.erase(found);
					return true;
				}
			}
			return !object.depleted && object.hit_flash_seconds <= 0.0 && object.shake_seconds <= 0.0;
		});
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
		const bool is_mailbox = open.dialog_kind == static_cast<std::uint8_t>(game::gameobject_dialog_kind::mailbox);
		const bool is_cooking =
			open.dialog_kind == static_cast<std::uint8_t>(game::gameobject_dialog_kind::cooking_station);
		if (!is_mailbox && !is_cooking)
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
		m_object_window_kind = open.dialog_kind;
		end_held_move(); // the window may eat the mouse-up: no held move outlives its opening (HB-0576)
		if (is_cooking)
		{
			open_cooking_station(open.object_id);
			return;
		}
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
		close_object_window_dialogs();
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
		close_object_window_dialogs();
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

	void in_game_screen::draw_object_frame(renderer& target, sprite& art, std::size_t frame, int anchor_x, int anchor_y,
	                                       std::uint8_t alpha, bool brightened)
	{
		if (alpha >= opaque_alpha)
		{
			art.draw(target, frame, anchor_x, anchor_y);
		}
		else
		{
			art.draw_tinted(target, frame, anchor_x, anchor_y,
			                color{untinted_color.r, untinted_color.g, untinted_color.b, alpha});
		}
		if (brightened)
		{
			// the additive brightening pass over the same frame
			art.draw_tinted_additive(target, frame, anchor_x, anchor_y, ui_colors::object_hover_brighten);
		}
	}

	void in_game_screen::draw_ground_layer_objects(renderer& target, double extra_seconds)
	{
		m_ground_layer_objects.clear(); // keeps the capacity: the steady state allocates nothing
		if (!m_map_ready)
		{
			return;
		}
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		for (const auto& entry : m_map_objects)
		{
			const map_object& object = entry.second;
			if (!object_draw_layers::is_ground(object.display_id))
			{
				continue;
			}
			const object_art_extent extent = object_art_extent_of(object.display_id, object.is_stump());
			const rect art{origin_x + object.tile_x * tile_pixels + extent.left,
			               origin_y + object.tile_y * tile_pixels + extent.top, extent.width, extent.height};
			if (reaches_view(art, object_cull_margin_pixels))
			{
				m_ground_layer_objects.push_back(&object);
			}
		}
		// one fixed order where two overlap (the map's own iteration order is not one): back rows first
		std::ranges::sort(m_ground_layer_objects, [](const map_object* left, const map_object* right)
		{
			if (left->tile_y != right->tile_y)
			{
				return left->tile_y < right->tile_y;
			}
			if (left->tile_x != right->tile_x)
			{
				return left->tile_x < right->tile_x;
			}
			return left->display_id < right->display_id;
		});
		const std::uint32_t hovered_id = hovered_object_id();
		const map_object* hovered = nullptr;
		if (const auto found = m_map_objects.find(hovered_id); found != m_map_objects.end())
		{
			hovered = &found->second;
		}
		for (const map_object* object : m_ground_layer_objects)
		{
			const object_art_ref ref = object_art_of(object->display_id, object->is_stump());
			sprite* const tinted = object_tinted_art(*object);
			sprite& art = tinted != nullptr ? *tinted : *ref.art;
			const std::size_t frame =
				tinted != nullptr ? 0 : object_frame_now(*object, ref, m_ambient_life_seconds + extra_seconds);
			const int anchor_x = origin_x + object->tile_x * tile_pixels - object_anchor_offset
			                     + object_shake_offset_px(*object);
			const int anchor_y = origin_y + object->tile_y * tile_pixels - object_anchor_offset;
			draw_object_frame(target, art, frame, anchor_x, anchor_y, object_alpha(*object),
			                  object == hovered || object->hit_flash_seconds > 0.0);
		}
	}

	void in_game_screen::stamp_ground_layer_objects(renderer& target, double extra_seconds,
	                                                std::optional<color> mask_tint)
	{
		// the dropped item's mark (grass_ground_item_mark): blue past coverage, so the rows keep no sprite and no light
		// is cut, while every blade over the art is dropped; whatever stands on it stamps over the mark afterwards.
		// HB-0808: the mark's blue carries the object's edge intrusion (grass_ground_mark_blue), red stays 0
		for (const map_object* object : m_ground_layer_objects)
		{
			const object_art_ref ref = object_art_of(object->display_id, object->is_stump());
			if (ref.shadows == nullptr)
			{
				continue;
			}
			const color mark = mask_tint.value_or(color{0, 0, grass_ground_mark_blue(object->display_id), opaque_alpha});
			const std::size_t frame = object_frame_now(*object, ref, m_ambient_life_seconds + extra_seconds);
			ref.shadows->draw_silhouette(target, ref.sheet, frame,
			                             m_camera.origin_x() + object->tile_x * tile_pixels - object_anchor_offset
			                                 + object_shake_offset_px(*object),
			                             m_camera.origin_y() + object->tile_y * tile_pixels - object_anchor_offset, mark,
			                             mask_tint ? tint_blend::additive : tint_blend::mark);
		}
	}

	std::span<const game::footprint_offset> in_game_screen::ground_cover_tiles(std::uint16_t display_id)
	{
		// a pixel the stamp's mark holds: past half coverage (grass_blades.hlsl item_mark_threshold)
		constexpr std::uint8_t covered_alpha = 128;
		if (display_id >= m_ground_covers.size())
		{
			m_ground_covers.resize(static_cast<std::size_t>(display_id) + 1);
		}
		ground_layer_cover& cover = m_ground_covers[display_id];
		if (cover.measured)
		{
			return cover.tiles;
		}
		const object_art_ref ref = object_art_of(display_id);
		const hb::shared::sprite_sheet::sprite_frame frame = ref.art->get_frame(ref.frame);
		if (ref.shadows == nullptr || !ref.shadows->is_loaded() || frame.width == 0 || frame.height == 0)
		{
			return cover.tiles; // the art is not loaded yet: measured again on the next sight
		}
		cover.measured = true;
		cover.tiles.clear();
		// the art's rect relative to the anchor tile's corner, as draw_ground_layer_objects places it
		const int art_left = frame.pivot_x - object_anchor_offset;
		const int art_top = frame.pivot_y - object_anchor_offset;
		const int first_x = static_cast<int>(std::floor(static_cast<double>(art_left) / tile_pixels));
		const int first_y = static_cast<int>(std::floor(static_cast<double>(art_top) / tile_pixels));
		const int last_x = static_cast<int>(std::floor(static_cast<double>(art_left + frame.width - 1) / tile_pixels));
		const int last_y = static_cast<int>(std::floor(static_cast<double>(art_top + frame.height - 1) / tile_pixels));
		const auto tile_covered = [&](int tile_dx, int tile_dy)
		{
			const int left = tile_dx * tile_pixels - art_left;
			const int top = tile_dy * tile_pixels - art_top;
			for (int y = top; y < top + tile_pixels; ++y)
			{
				for (int x = left; x < left + tile_pixels; ++x)
				{
					if (ref.shadows->alpha_at(ref.sheet, ref.frame, x, y) < covered_alpha)
					{
						return false;
					}
				}
			}
			return true;
		};
		for (int tile_dy = first_y; tile_dy <= last_y; ++tile_dy)
		{
			for (int tile_dx = first_x; tile_dx <= last_x; ++tile_dx)
			{
				if (tile_covered(tile_dx, tile_dy))
				{
					cover.tiles.push_back({static_cast<std::int8_t>(tile_dx), static_cast<std::int8_t>(tile_dy)});
				}
			}
		}
		return cover.tiles;
	}
} // namespace hb::client
