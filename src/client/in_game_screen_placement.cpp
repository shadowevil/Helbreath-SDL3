#include "in_game_screen.h"

#include "content_cache.h"
#include "item_text.h"
#include "world_colors.h"

#include "shared/game/pathfinding.h"
#include "shared/net/protocol.h"

#include <algorithm>
#include <cstdint>

// The in-game screen's placeable objects (HB-0660): using the cooking kit arms a ghost on the eight tiles around the
// player; a left click on the world sends the place request. Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace net = hb::shared::net;

	void in_game_screen::begin_placing_object(const panel_item& item, const net::item_effect_cache_row& effect)
	{
		// the station window holds the movement lock; a ghost armed under it would outlive the window
		if (m_player_dead || !m_networked || m_item_use_state == item_use_state::using_station)
		{
			return;
		}
		const net::gameobject_interaction_cache_row* type =
			m_context.content.gameobject_interaction_of(static_cast<std::uint32_t>(effect.value_min));
		m_dye_tool_row_id = 0; // one pick at a time
		m_placing_item_row_id = item.row_id;
		m_placing_display_id = type != nullptr ? type->display_id : std::uint16_t{0};
		m_placing_gameobject_id = static_cast<std::uint32_t>(effect.value_min);
		m_item_use_state = item_use_state::placing_object;
		m_status_feed.push(status_kind::info, "feed.placing_object_hint",
		                   {item_text::display_name(m_context.content, item.name)});
	}

	void in_game_screen::cancel_placing_object(bool announce)
	{
		if (m_item_use_state != item_use_state::placing_object)
		{
			return;
		}
		m_item_use_state = item_use_state::none;
		m_placing_item_row_id = 0;
		m_placing_display_id = 0;
		m_placing_gameobject_id = 0;
		if (announce)
		{
			show_local_notice("feed.placing_cancelled", status_kind::info);
		}
	}

	game::tile_coord in_game_screen::placement_snap_tile() const
	{
		const game::tile_coord hovered = tile_at_screen(m_context.mouse_x, m_context.mouse_y);
		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		// pulled onto the ring of eight; the player's own tile stays itself (and is refused as not adjacent)
		return game::tile_coord{player_x + std::clamp(hovered.x - player_x, -1, 1),
		                        player_y + std::clamp(hovered.y - player_y, -1, 1)};
	}

	bool in_game_screen::placement_free_tile(int tile_x, int tile_y) const
	{
		// terrain, water and every streamed footprint; the server checks the same and adds the dead-spot rule
		if (!m_map.is_passable(tile_x, tile_y))
		{
			return false;
		}
		if (m_player.tile_x() == tile_x && m_player.tile_y() == tile_y)
		{
			return false;
		}
		for (const auto& entry : m_remote_entities)
		{
			if (entry.second.sim != nullptr && !entry.second.client_only && entry.second.sim->tile_x() == tile_x &&
			    entry.second.sim->tile_y() == tile_y)
			{
				return false; // a body, a corpse included
			}
		}
		for (const auto& entry : m_map_objects)
		{
			if (entry.second.tile_x == tile_x && entry.second.tile_y == tile_y)
			{
				return false;
			}
		}
		for (const auto& entry : m_ground_items)
		{
			if (entry.second.tile_x == tile_x && entry.second.tile_y == tile_y)
			{
				return false;
			}
		}
		return true;
	}

	in_game_screen::placement_verdict in_game_screen::placement_check() const
	{
		placement_verdict verdict;
		verdict.tile = placement_snap_tile();
		verdict.adjacent =
			game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(), verdict.tile.x, verdict.tile.y) == 1;
		if (!verdict.adjacent || !placement_free_tile(verdict.tile.x, verdict.tile.y))
		{
			return verdict;
		}
		// the whole footprint, not only the anchor
#ifdef DEF_CLAUDE_TESTING
		const std::span<const game::footprint_offset> footprint =
			display_footprint(m_placing_display_id, m_placing_gameobject_id); // HB-0806: the art's edited footprint
#else
		const std::span<const game::footprint_offset> footprint = type_footprint(m_placing_gameobject_id);
#endif
		for (const game::footprint_offset& offset : footprint)
		{
			if (!placement_free_tile(verdict.tile.x + offset.dx, verdict.tile.y + offset.dy))
			{
				return verdict;
			}
		}
		verdict.valid = true;
		return verdict;
	}

	void in_game_screen::send_place_gameobject_request(game::tile_coord tile)
	{
		net::place_gameobject_request request;
		request.item_row_id = m_placing_item_row_id;
		request.x = static_cast<std::int16_t>(tile.x);
		request.y = static_cast<std::int16_t>(tile.y);
		m_connection.queue(request.serialize());
	}

	bool in_game_screen::handle_placing_event(const event& incoming)
	{
		const bool escape = incoming.type == event_type::key_down && incoming.key == key_code::escape;
		const bool right_click = incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::right;
		if (escape || right_click)
		{
			cancel_placing_object(true);
			return true;
		}
		if (incoming.type != event_type::mouse_button_down || incoming.button != mouse_button::left)
		{
			return false;
		}
		// the HUD and the windows keep their own clicks; only the world places
		if (m_dialogs.point_over_any_open_window(m_context) || hud_scale_rect(hud_bar_rect()).contains(incoming.x, incoming.y))
		{
			return false;
		}
		const placement_verdict verdict = placement_check();
		if (!verdict.valid)
		{
			show_notice(verdict.adjacent ? net::notice_code::placement_blocked : net::notice_code::placement_not_adjacent);
			return true; // the ghost stays armed for another try
		}
		send_place_gameobject_request(verdict.tile);
		m_item_use_state = item_use_state::none;
		m_placing_item_row_id = 0;
		m_placing_display_id = 0;
		m_placing_gameobject_id = 0;
		return true;
	}

	void in_game_screen::draw_placement_ghost(renderer& target, double extra_seconds)
	{
		if (m_item_use_state != item_use_state::placing_object || m_placing_display_id == 0 || m_player_dead)
		{
			return;
		}
		const placement_verdict verdict = placement_check();
		draw_object_ghost(target, m_placing_display_id, verdict.tile,
		                  verdict.valid ? world_colors::placement_ghost_valid : world_colors::placement_ghost_refused,
		                  extra_seconds);
	}

	void in_game_screen::draw_object_ghost(renderer& target, std::uint16_t display_id, game::tile_coord tile,
	                                       const color& tint, double extra_seconds)
	{
		const object_art_ref ref = object_art_of(display_id);
		std::size_t frame = ref.frame;
		if (ref.animation != nullptr)
		{
			const double time = m_ambient_life_seconds + extra_seconds;
			frame += static_cast<std::size_t>(
				animation_frame_offset(*ref.animation, time, tree_phase_of(tile.x, tile.y)));
		}
		const int anchor_x = m_camera.origin_x() + tile.x * tile_pixels - object_anchor_offset;
		const int anchor_y = m_camera.origin_y() + tile.y * tile_pixels - object_anchor_offset;
		ref.art->draw_tinted(target, frame, anchor_x, anchor_y, tint);
	}
} // namespace hb::client
