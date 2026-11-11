#include "in_game_screen.h"
#include "ui_colors.h"
#include "world_colors.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "angles.h" // degrees_per_radian (the arrow's turn)
#include "asset_archives.h" // loaded_sprite (the arrow's sheet)
#include "content_cache.h"
#include "item_catalog.h" // item_display::effect (HB-0861)
#include "item_text.h" // affix_value_of: the worn copies' Agile
#include "lang.h"
#include "sprite.h"

#include "shared/game/affix.h" // hasted_swing_ms, affix_haste_max (HB-0840)
#include "shared/game/creature.h" // creature_action (a creature's dying pose)
#include "shared/game/dialogue.h"
#include "shared/game/entity_action.h" // post_action_move_hold_seconds, shared with the server
#include "shared/game/item.h"
#include "shared/game/ranged_attack.h" // the shot reach and the ranged-weapon test, shared with the server
#include "shared/game/relationship.h"
#include "shared/game/tile_flags.h"
#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

// The in-game screen's interaction: picking, the cursor, held actions, attacks, pickup and NPC talk.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace units = hb::shared::units;

	bool in_game_screen::zone_blocks_damage(const game::entity& target) const
	{
		// In a no-combat zone a swing does nothing, so the cursor does not advertise one.
		return !m_map_damage_allowed || game::is_no_damage_tile(m_map, m_player.tile_x(), m_player.tile_y()) ||
		       game::is_no_damage_tile(m_map, target.tile_x(), target.tile_y());
	}

	bool in_game_screen::attackable_target(const remote_entity& remote) const
	{
		if (remote.sim == nullptr || remote.dead || remote.client_only)
		{
			return false; // a corpse is identifiable (read who died) but never a target; the server refuses too
		}
		const game::entity& target = *remote.sim;
		if (target.is_invulnerable())
		{
			return false; // HB-0876: a keeper takes no blow, so no swing, Ctrl or not, and no sword cursor
		}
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
		// HB-0378: the server's own table, creatures and players alike - hostile always; non-hostile needs Ctrl,
		// and never with safe mode on
		return game::may_strike(permission, m_context.game.safe_attack, action_held(input_action::attack_friendly));
	}

	std::uint8_t in_game_screen::attack_modes_now() const
	{
		// HB-0378: both halves raw, the Home-key latch and a held Ctrl; the server reads them through may_strike
		return hb::shared::net::pack_attack_modes(m_context.game.safe_attack, action_held(input_action::attack_friendly));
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
		// HB-0597: an armed dye picks an item, so it shows 1999's item-select reticle everywhere
		if (m_dye_tool_row_id != 0)
		{
			return cursor_frame_select_item;
		}
		// HB-0660 / HB-0715: an armed placement or rod shows the same item-use reticle everywhere (user rule, 2026-10-22:
		// every usable item that asks for a target shows it)
		if (m_item_use_state == item_use_state::placing_object || m_item_use_state == item_use_state::fishing)
		{
			return cursor_frame_select_item;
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
					return cursor_frame_interact; // HB-0636: a talkable NPC: a click opens the conversation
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
		// HB-0679: last, so an entity, object or item on the tile keeps its own cursor
		if (is_hovering_teleport_tile())
		{
			return cursor_frame_teleport;
		}
		return cursor_frame_default;
	}

	bool in_game_screen::is_hovering_teleport_tile() const
	{
		return m_phase == phase::entered && !m_teleport_tiles.empty() && m_teleport_hover.valid &&
		       m_teleport_hover.hovering;
	}

	void in_game_screen::update_teleport_hover()
	{
		bool over_world = m_phase == phase::entered && !m_teleport_tiles.empty();
		if (over_world)
		{
			// over UI, not the world
			over_world = !m_dialogs.point_over_any_open_window(m_context) &&
			             !pointer_on_hud(m_context.mouse_x, m_context.mouse_y);
		}
		if (!over_world)
		{
			m_teleport_hover = teleport_hover_cache{};
			m_teleport_smoke.set_hovered_tile(false, 0, 0);
			return;
		}
		const game::tile_coord pointer = tile_at_screen(m_context.mouse_x, m_context.mouse_y);
		const game::tile_coord player{m_player.tile_x(), m_player.tile_y()};
		const bool illusion = illusion_inverts_movement();
		refresh_path_regions(); // a refresh that changes anything drops the cache
		if (!m_teleport_hover.valid || !(m_teleport_hover.pointer_tile == pointer) ||
		    !(m_teleport_hover.player_tile == player) || m_teleport_hover.illusion != illusion)
		{
			m_teleport_hover.valid = true;
			m_teleport_hover.pointer_tile = pointer;
			m_teleport_hover.player_tile = player;
			m_teleport_hover.illusion = illusion;
			m_teleport_hover.hovering = m_teleport_tiles.contains(pack_tile(pointer.x, pointer.y));
			m_teleport_hover.pad_tile = pointer;
			if (!m_teleport_hover.hovering)
			{
				// HB-0807: ground a click would snap onto a pad counts as that pad
				if (const auto snapped = teleport_snap_aim(player, pointer))
				{
					m_teleport_hover.hovering = true;
					m_teleport_hover.pad_tile = *snapped;
				}
			}
		}
		m_teleport_smoke.set_hovered_tile(m_teleport_hover.hovering, m_teleport_hover.pad_tile.x,
		                                  m_teleport_hover.pad_tile.y);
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
		// make the hand jump between them) and the item-select reticle (1999 aims with its centre); every other
		// cursor keeps the pointer's top-left tip anchor.
		const int frame = cursor_frame();
		return frame == cursor_frame_grab_1 || frame == cursor_frame_grab_2 || frame == cursor_frame_select_item;
	}

	const remote_entity* in_game_screen::remote_of(std::uint32_t object_id) const
	{
		const auto found = m_remote_entities.find(object_id);
		return found != m_remote_entities.end() ? &found->second : nullptr;
	}

	const game::entity* in_game_screen::world_entity_of(std::uint32_t object_id) const
	{
		if (object_id == m_player.id())
		{
			return &m_player;
		}
		const remote_entity* remote = remote_of(object_id);
		return remote != nullptr ? remote->sim.get() : nullptr;
	}

	bool in_game_screen::world_entity_is_player(std::uint32_t object_id) const
	{
		const remote_entity* remote = object_id == m_player.id() ? nullptr : remote_of(object_id);
		return remote == nullptr || !remote->is_creature;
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
			if (remote.sim == nullptr || remote.client_only)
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

		if (best == nullptr)
		{
			return cursor_pick{};
		}
		return pick_of(best_id, *best);
	}

	cursor_pick in_game_screen::pick_of(std::uint32_t id, const remote_entity& remote)
	{
		cursor_pick pick;
		pick.id = id;
		pick.is_player = !remote.is_creature;
		pick.dead = remote.dead;
		pick.identifiable = true;
		pick.attackable = attackable_target(remote);
		pick.interactable = npc_interactable(remote);
		return pick;
	}

	void in_game_screen::reveal_under_self(int logical_x, int logical_y, cursor_pick& hit, self_pick& self)
	{
		if (!self.on_sprite || !self.hides_pick)
		{
			return; // only our own body hiding the point is resolved here; every other overlap stays as picked
		}
		const game::tile_coord tile = tile_at_screen(logical_x, logical_y);
		if (tile.x == m_player.tile_x() && tile.y == m_player.tile_y())
		{
			return; // our own tile: the click stays ours (pickup)
		}
		for (const auto& [id, remote] : m_remote_entities)
		{
			if (remote.sim != nullptr && !remote.client_only && remote.sim->tile_x() == tile.x &&
			    remote.sim->tile_y() == tile.y)
			{
				hit = pick_of(id, remote);
				self.hides_pick = false;
				return;
			}
		}
	}

	void in_game_screen::update_cursor_pick()
	{
		m_cursor_pick = pick_at(m_context.mouse_x, m_context.mouse_y);
		m_cursor_self = self_pick_at(m_context.mouse_x, m_context.mouse_y, m_cursor_pick);
		reveal_under_self(m_context.mouse_x, m_context.mouse_y, m_cursor_pick, m_cursor_self);
		m_hovered_creature_id = m_cursor_pick.id;
		// an open window sits in front of any object; our own drawn body in front of all but a strike node
		m_cursor_object_id = m_dialogs.point_over_any_open_window(m_context)
		                         ? 0
		                         : interactive_object_past_self(m_context.mouse_x, m_context.mouse_y,
		                                                        m_cursor_self.on_sprite);
	}

	void in_game_screen::send_attack_request(std::uint32_t target_id, std::uint8_t attack_type,
	                                         std::uint8_t stance)
	{
		hb::shared::net::attack_request request;
		request.target_id = target_id;
		request.attack_type = attack_type;
		request.stance = stance;
		// the latch and a held Ctrl at the swing (HB-0378), the same two the cursor gates on
		request.attack_modes = attack_modes_now();
		m_connection.queue(request.serialize());
#ifdef DEF_CLAUDE_TESTING
		journal_attack_request(target_id, attack_type, request.attack_modes);
#endif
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
		// HB-0480: the feed names the pickup once the next bag snapshot proves the item arrived
		if (const auto found = m_ground_items.find(ground_instance_id); found != m_ground_items.end())
		{
			m_pending_pickup_item_id = found->second.item_id;
			m_pending_pickup_name = found->second.item_name;
			m_pending_pickup_affix_id = found->second.affix_id;
			m_pending_pickup_color_id = found->second.color_id;
			m_pending_pickup_seconds = pickup_report_window_seconds;
		}
		// no sound here: the server may refuse (another side's item); it plays when the bag proves the arrival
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
		// HB-0645: held over the node being struck, keep striking (update_object_strike swings); off it, stop
		if (m_strike_object_id != 0)
		{
			if (hovered_object_id() == m_strike_object_id)
			{
				m_pickup_held = false;
				m_mouse_held = false;
				return;
			}
			m_strike_object_id = 0;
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
		// HB-0648: held over the node being struck, keep striking (update_object_strike swings); off it, stop
		if (m_strike_object_id != 0)
		{
			if (hovered_object_id() == m_strike_object_id)
			{
				m_pickup_held = false;
				return;
			}
			m_strike_object_id = 0;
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
		// Predict the swing: the stance picks the pose; a critical is a plain swing. A bow in combat stance has
		// its shot pose; in peace stance it swings attack_peace like any weapon.
		game::entity_action pose =
			m_player.is_combat_stance() ? game::entity_action::attack_combat : game::entity_action::attack_peace;
		if (shoots_arrows())
		{
			pose = game::entity_action::bow_attack;
		}
		if (wields_ranged_weapon() && !shoots_arrows())
		{
			attack_type = attack_type_basic; // a peace-stance bow swing is always basic (a stance change mid-chase)
		}
		// HB-0840 E.7: Agile shortens the whole swing or shot first (bows too, user 2026-11-03); the STR slow then
		// stretches the hasted swing's wind-up
		predict_own_swing_haste();
		m_player.start_action(pose);
		if (pose == game::entity_action::bow_attack)
		{
			m_predicted_shots.push_back({target_id, own_release_seconds(m_player)}); // paired with its attack_event
		}
		// HB-0775: a melee swing short of its weapon's STR winds up slower (the shot never does)
		m_own_swing_slow_pct = pose == game::entity_action::bow_attack ? 0 : own_swing_slow_pct();
		// busy for the swing duration, its slow wind-up included (the server's swing floor); the next swing /
		// settle-to-stand waits it out (only the dash adds an impact hold, set in engage_target)
		m_swing_busy_seconds = m_player.action_duration(m_player.action()) +
		                       swing_wind_up_extra_seconds(m_own_swing_slow_pct, m_own_swing_seconds);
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
		m_strike_object_id = 0; // HB-0645: and any resource strike
		const std::uint32_t target_id = target.id();
		const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(), target.tile_x(),
		                                           target.tile_y());

		// attack type from held modifiers. A dash is a movement, so it is only a left-click option (allow_move)
		// and only from exactly the dash distance; Alt = critical (the long-reach strike); else basic. A bow never
		// dashes, and its critical reaches its full range (user, 2026-10-06). A bow in PEACE stance is a plain
		// melee-reach swing whatever the modifiers (user, 2026-10-06). A dash, like a critical, needs full mastery
		// in the swing's skill (HB-0777); below it the click is a basic attack.
		const bool ranged = wields_ranged_weapon();
		const bool peace_bow = ranged && !shoots_arrows();
		std::uint8_t type = attack_type_basic;
		if (action_held(input_action::critical_strike) && !peace_bow && critical_strike_held()) // HB-0424: none held -> basic
		{
			type = attack_type_critical;
		}
		else if (!ranged && allow_move && action_held(input_action::run) && reach == dash_distance_tiles &&
		         weapon_mastery_full())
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
				predict_own_swing_haste(); // HB-0840: a dash's swing is hasted as any melee swing
				m_player.start_lunge(game::direction_from_delta(dx, dy),
				                     static_cast<std::uint8_t>(m_player.is_combat_stance()
				                                                   ? game::entity_action::attack_combat
				                                                   : game::entity_action::attack_peace));
				// hold the down-strike frame so the lunge lands with impact (the original's attack-move beat)
				m_player.hold_action_frame(dash_strike_frame, dash_strike_hold_extra);
				// includes the impact hold, and a slow wind-up (HB-0775) as any melee swing
				m_own_swing_slow_pct = own_swing_slow_pct();
				m_swing_busy_seconds = m_player.action_duration(m_player.action()) +
				                       swing_wind_up_extra_seconds(m_own_swing_slow_pct, m_own_swing_seconds);
				if (m_networked)
				{
					send_attack_request(target_id, attack_type_dash,
					                    m_player.is_combat_stance() ? stance_combat : stance_peace);
				}
				return;
			}
			type = attack_type_basic; // could not dash right now: treat as a basic approach/strike
		}

		// BASIC / CRITICAL / SHOT: strike now if within this type's reach (basic = 1 tile, critical = crit reach, a
		// bow the shared ranged rule); else engage + (left click only) walk/run in, queuing the swing for arrival.
		const bool in_range = attack_in_reach(target, type);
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
			if (!in_range && reach >= hand_reach_tiles && allow_move)
			{
				m_mouse_held = false; // a chase-to-attack is a one-shot approach, not a held drag-repath
				m_repath_timer_seconds = 0.0;
				issue_move_to(target.tile_x(), target.tile_y());
			}
			// right click (no allow_move) out of reach: nothing moves; the pending self-cancels next update
		}
	}

	const panel_item* in_game_screen::wielded_weapon_piece() const
	{
		for (const panel_item& piece : m_equipped_items)
		{
			const auto slot = static_cast<game::equip_position>(piece.equip_position);
			const bool weapon_slot = slot == game::equip_position::right_hand || game::occupies_both_hands(slot);
			if (weapon_slot && m_context.content.item_of(static_cast<std::uint16_t>(piece.item_id)) != nullptr)
			{
				return &piece;
			}
		}
		return nullptr;
	}

	game::swing_item in_game_screen::wielded_swing_item() const
	{
		const panel_item* piece = wielded_weapon_piece();
		return piece != nullptr ? piece_swing_item(*piece) : game::swing_item{};
	}

	game::swing_item in_game_screen::piece_swing_item(const panel_item& piece) const
	{
		const hb::shared::net::item_cache_row* definition =
			m_context.content.item_of(static_cast<std::uint16_t>(piece.item_id));
		if (definition == nullptr)
		{
			return {};
		}
		// 0 of a positive max is broken, and a broken weapon is no weapon (the server's rule too)
		const bool broken = piece.max_durability > 0 && piece.current_durability <= 0;
		return hb::shared::game::swing_item_of(*definition, broken);
	}

	int in_game_screen::own_swing_slow_pct() const
	{
		const panel_item* piece = wielded_weapon_piece();
		if (piece == nullptr)
		{
			return 0;
		}
		// the server's swung_melee_weapon: a held, unbroken, damaging non-ranged weapon (a bow never slows a swing)
		const game::swing_item swing = piece_swing_item(*piece);
		if (swing.ranged || !game::trains_swing(swing, false))
		{
			return 0;
		}
		return game::swing_slow_pct(own_full_stats().strength, piece->requirements, m_full_swing_slowest_pct);
	}

	int in_game_screen::own_swing_haste_pct() const
	{
		// E.7: every worn, unbroken copy's Agile, as the server's combat profile sums it (broken gear gives nothing)
		const int haste =
			worn_effect_total(m_context.content, m_equipped_items, game::item_effect::attack_speed_percent);
		return std::clamp(haste, 0, game::affix_haste_max);
	}

	double in_game_screen::hasted_swing_seconds(int haste_pct) const
	{
		if (m_stats.attack_swing_ms <= 0)
		{
			return m_attack_swing_seconds; // no world_rules yet: the default timing stays
		}
		return static_cast<double>(
				   game::hasted_swing_ms(m_stats.attack_swing_ms, haste_pct, m_attack_swing_floor_ms)) /
		       units::milliseconds_per_second;
	}

	void in_game_screen::predict_own_swing_haste()
	{
		m_own_swing_haste_pct = own_swing_haste_pct();
		m_own_swing_seconds = hasted_swing_seconds(m_own_swing_haste_pct);
		m_player.set_attack_swing_seconds(m_own_swing_seconds); // the action clocks play the hasted swing
	}

	void in_game_screen::retime_remote_swing(remote_entity& remote, int haste_pct)
	{
		remote.swing_seconds = hasted_swing_seconds(haste_pct);
		if (!remote.is_creature && remote.sim != nullptr)
		{
			static_cast<game::player&>(*remote.sim).set_attack_swing_seconds(remote.swing_seconds);
		}
	}

	double in_game_screen::swing_seconds_of(const remote_entity& remote) const
	{
		return remote.swing_seconds > 0.0 ? remote.swing_seconds : m_attack_swing_seconds;
	}

	double in_game_screen::swing_wind_up_extra_seconds(int slow_pct, double swing_seconds)
	{
		const game::swing_timing timing = game::wind_up_timing(swing_seconds, game::attack_impact_fraction, slow_pct);
		return timing.total - swing_seconds;
	}

	void in_game_screen::adopt_own_swing_haste_pct(int server_haste_pct)
	{
		if (server_haste_pct >= m_own_swing_haste_pct || m_swing_busy_seconds <= 0.0 || m_player.action_finished())
		{
			return; // never shortened: the predicted gate already waits at least the server's swing
		}
		const double server_seconds = hasted_swing_seconds(server_haste_pct);
		m_swing_busy_seconds += server_seconds - m_own_swing_seconds;
		m_own_swing_haste_pct = server_haste_pct;
		m_own_swing_seconds = server_seconds;
	}

	void in_game_screen::adopt_own_swing_slow_pct(int server_slow_pct)
	{
		// the swing the echo answers is still playing; a later one was predicted with its own stats
		const auto action = static_cast<game::entity_action>(m_player.action());
		const bool swinging =
			action == game::entity_action::attack_peace || action == game::entity_action::attack_combat;
		if (!swinging || m_player.action_finished() || m_swing_busy_seconds <= 0.0 ||
		    server_slow_pct <= m_own_swing_slow_pct)
		{
			return; // never shortened: the gate already covers the server's floor
		}
		m_swing_busy_seconds += swing_wind_up_extra_seconds(server_slow_pct, m_own_swing_seconds) -
		                        swing_wind_up_extra_seconds(m_own_swing_slow_pct, m_own_swing_seconds);
		m_own_swing_slow_pct = server_slow_pct; // the rest of the wind-up plays at the server's stretch
	}

	void in_game_screen::advance_player(game::entity& subject, int slow_pct, double swing_seconds,
	                                    double step_seconds)
	{
		const auto action = static_cast<game::entity_action>(subject.action());
		const bool melee_swing =
			action == game::entity_action::attack_peace || action == game::entity_action::attack_combat;
		if (!melee_swing || slow_pct <= 0 || subject.action_finished() || swing_seconds <= 0.0)
		{
			subject.advance(step_seconds);
			return;
		}
		// The art clock runs at (f x S) / impact until it reaches the impact, then at the normal pace: the frames
		// before the impact frame take the whole extra, and the impact lands on the same art frame. Only the action
		// clocks scale; a slide still gliding into its tile keeps real time.
		const game::swing_timing timing = game::wind_up_timing(swing_seconds, game::attack_impact_fraction, slow_pct);
		const double art_impact_seconds = game::attack_impact_fraction * swing_seconds;
		const double wind_up_rate = timing.impact > 0.0 ? art_impact_seconds / timing.impact : 1.0;
		const double frames = static_cast<double>(game::timing_of(action).frames_per_direction);
		const double frame_seconds = swing_seconds / frames; // set_attack_swing_seconds' period
		const double art_to_impact = art_impact_seconds - subject.animation_phase() * frame_seconds;
		if (art_to_impact <= 0.0)
		{
			subject.advance(step_seconds); // the follow-through: unchanged
			return;
		}
		const double real_to_impact = art_to_impact / wind_up_rate;
		if (step_seconds <= real_to_impact)
		{
			subject.advance(step_seconds, wind_up_rate);
			return;
		}
		// the impact falls inside this step: the wind-up's last stretch, then the rest at the normal pace
		subject.advance(real_to_impact, wind_up_rate);
		subject.advance(step_seconds - real_to_impact);
	}

	bool in_game_screen::wields_ranged_weapon() const
	{
		const game::swing_item item = wielded_swing_item();
		return item.held && !item.broken && item.ranged;
	}

	bool in_game_screen::shoots_arrows() const
	{
		return m_player.is_combat_stance() && wields_ranged_weapon();
	}

	bool in_game_screen::attack_in_reach(const game::entity& target, std::uint8_t attack_type) const
	{
		if (shoots_arrows())
		{
			// the server's own check, so a click it would refuse never sends; a big window shows tiles this refuses
			return game::in_ranged_reach(target.tile_x() - m_player.tile_x(), target.tile_y() - m_player.tile_y(),
			                             m_ranged_max_range_tiles);
		}
		const int reach =
			game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(), target.tile_x(), target.tile_y());
		// a peace-stance bow is a plain swing: its critical has no long reach
		const bool long_critical = attack_type == attack_type_critical && !wields_ranged_weapon();
		// HB-0861: a wielded weapon's melee_reach_tiles (Storm Bringer) lifts the basic maximum, as the server's profile does
		const int weapon_reach = own_weapon_reach_tiles();
		const int max_reach = long_critical ? std::max(m_crit_attack_range, weapon_reach)
		                                    : std::max(hand_reach_tiles, weapon_reach);
		return reach >= hand_reach_tiles && reach <= max_reach;
	}

	int in_game_screen::own_weapon_reach_tiles() const
	{
		const panel_item* piece = wielded_weapon_piece();
		if (piece == nullptr || piece->is_broken())
		{
			return 0; // a broken weapon is no weapon (the server's rule)
		}
		return item_text::copy_effect_value(m_context.content, piece->effect_ids, piece->affix_id,
		                                    game::item_effect::melee_reach_tiles);
	}

	bool in_game_screen::pending_shot_in_reach() const
	{
		if (m_pending_attack_id == 0 || !shoots_arrows())
		{
			return false;
		}
		const auto found = m_remote_entities.find(m_pending_attack_id);
		if (found == m_remote_entities.end() || !attackable_target(found->second))
		{
			return false;
		}
		return attack_in_reach(*found->second.sim, m_pending_attack_type);
	}

	void in_game_screen::resolve_melee_event(const hb::shared::net::attack_event& event, game::entity* attacker,
	                                         game::entity* target, remote_entity* attacker_remote,
	                                         remote_entity* target_remote)
	{
		namespace net = hb::shared::net;
		const double swing_duration = attacker != nullptr ? attacker->action_duration(attacker->action()) : 0.0;
		// HB-0775: a slow swing's impact moves by its whole extra wind-up, k x S of the full swing as the animation
		// adds it (wind_up_timing), never k of a dash's hold-extended duration (the event's percent, the server's own)
		// HB-0840: the extra is k x S of THIS swing's full length, after its haste
		const double full_swing_seconds = attacker_remote != nullptr ? swing_seconds_of(*attacker_remote)
		                                                             : m_own_swing_seconds;
		const double impact_seconds = game::attack_impact_fraction * swing_duration +
		                              swing_wind_up_extra_seconds(static_cast<int>(event.swing_slow_pct),
		                                                          full_swing_seconds);
		// HB-0365: a critical swing crackles along its path from the impact, whatever it did
		start_critical_static(event, impact_seconds);
		play_weapon_swing_effect(attacker, attacker_remote, target, event.stance == stance_combat, impact_seconds);
		if (event.hit == net::attack_hit_pending)
		{
			// HB-0637: the swing only; its harm arrives in a swing_resolutions entry at the impact
			play_swing_sound(event, attacker, attacker_remote);
			return;
		}

		// the swing, the impact and the victim's voice - all bound in data, all positional so the mixer pans them
		// against the camera-centre listener
		play_attack_sounds(event, attacker, target, attacker_remote, target_remote);
		const net::swing_outcome outcome = event.hit == net::attack_hit_landed   ? net::swing_outcome::landed
		                                   : event.hit == net::attack_hit_evaded ? net::swing_outcome::evaded
		                                                                         : net::swing_outcome::missed;
		apply_melee_harm(net::swing_resolution{.attacker_id = event.attacker_id,
		                                       .target_id = event.target_id,
		                                       .outcome = outcome,
		                                       .attack_type = event.attack_type,
		                                       .damage = event.damage,
		                                       .killed = event.killed},
		                 target, impact_seconds);
	}

	void in_game_screen::play_weapon_swing_effect(const game::entity* attacker, const remote_entity* attacker_remote,
	                                              const game::entity* target, bool combat_swing, double impact_seconds)
	{
		// 1999 (MapData.cpp 2358) played it only when the attacker's Appr2 & 0xF000 was set, i.e. not in peace mode
		if (attacker == nullptr || !combat_swing)
		{
			return;
		}
		// the swinger's weapon display: the own gear for us, the streamed worn list for another player
		const std::vector<panel_item>* worn = attacker == &m_player ? &m_equipped_items
		                                       : attacker_remote != nullptr ? &attacker_remote->worn : nullptr;
		if (worn == nullptr)
		{
			return;
		}
		for (const panel_item& piece : *worn)
		{
			const auto slot = static_cast<game::equip_position>(piece.equip_position);
			if (slot != game::equip_position::right_hand && !game::occupies_both_hands(slot))
			{
				continue;
			}
			const item_catalog::item_display* display = item_catalog::get(piece.display_id);
			if (display != nullptr && !display->effect.empty())
			{
				// 1999 (StormBlade, effect 81) started it on the swinger at the strike frame and glided it to the
				// target's tile; update_pending_swing_effects spawns it when the impact arrives
				pending_swing_effect queued;
				queued.effect = display->effect;
				queued.from_x = attacker->tile_x() * tile_pixels + tile_pixels / 2.0;
				queued.from_y = attacker->tile_y() * tile_pixels + tile_pixels / 2.0;
				queued.has_target = target != nullptr;
				if (queued.has_target)
				{
					queued.to_x = target->tile_x() * tile_pixels + tile_pixels / 2.0;
					queued.to_y = target->tile_y() * tile_pixels + tile_pixels / 2.0;
				}
				queued.remaining_seconds = impact_seconds;
				m_pending_swing_effects.push_back(std::move(queued));
			}
			return;
		}
	}

	void in_game_screen::update_pending_swing_effects(double step_seconds)
	{
		for (auto it = m_pending_swing_effects.begin(); it != m_pending_swing_effects.end();)
		{
			it->remaining_seconds -= step_seconds;
			if (it->remaining_seconds > 0.0)
			{
				++it;
				continue;
			}
			const effect_handle handle =
				m_effects.spawn_once(it->effect, it->from_x, it->from_y, m_context.target, m_context.archives);
			if (it->has_target)
			{
				m_effects.travel_to(handle, it->to_x, it->to_y);
			}
			it = m_pending_swing_effects.erase(it);
		}
	}

	void in_game_screen::apply_melee_harm(const hb::shared::net::swing_resolution& harm, const game::entity* target,
	                                      double impact_seconds)
	{
		namespace net = hb::shared::net;
		// HB-0354: a surviving blow with damage staggers us on the server from now, ahead of the impact
		if (harm.target_id == m_player.id() && harm.damage > 0 && harm.killed == 0)
		{
			note_local_stagger();
		}

		// The damage number appears at the strike's impact, and only when the local player dealt or took it; the
		// impact is still queued for others, since the same queue plays the flinch.
		const bool local_is_involved = readout_is_local(harm.attacker_id, harm.target_id);
		// HB-0645: a blow at a resource node: its number and flash at the impact; the last blow depletes it now
		if (target == nullptr && m_map_objects.contains(harm.target_id))
		{
			if (harm.outcome == net::swing_outcome::landed)
			{
				pending_impact impact;
				impact.target_id = harm.target_id;
				impact.amount = harm.damage;
				impact.remaining_seconds = impact_seconds;
				impact.show_number = local_is_involved && harm.damage > 0;
				impact.flinch = false;
				impact.on_object = true;
				m_pending_impacts.push_back(impact);
			}
			if (harm.killed != 0)
			{
				play_tree_fall(harm.target_id);
				begin_object_depletion(harm.target_id, impact_seconds);
			}
			return;
		}
		if (harm.outcome == net::swing_outcome::landed && harm.damage > 0 && target != nullptr)
		{
			m_pending_impacts.push_back({harm.target_id, harm.damage, impact_seconds, local_is_involved});
		}
		else if (harm.outcome == net::swing_outcome::evaded && target != nullptr)
		{
			// The word lands where the blow would have; no flinch and no impact or pain sound.
			pending_impact impact;
			impact.target_id = harm.target_id;
			impact.remaining_seconds = impact_seconds;
			mark_evaded(impact, evade_source::melee, local_is_involved);
			m_pending_impacts.push_back(impact);
		}
		else if (harm.outcome == net::swing_outcome::dodged && target != nullptr)
		{
			queue_combat_word(harm.target_id, miss_word_line, impact_seconds, local_is_involved);
		}
		else if (harm.outcome == net::swing_outcome::blocked && target != nullptr)
		{
			queue_combat_word(harm.target_id, blocked_word_line, impact_seconds, true);
		}

		// Killed: the target plays and holds its dying pose; the local player's death opens the revive flow.
		if (harm.killed != 0 && target != nullptr)
		{
			apply_attack_kill(harm.target_id);
		}
	}

	void in_game_screen::apply_swing_resolutions(const hb::shared::net::message& incoming)
	{
		namespace net = hb::shared::net;
		const std::optional<net::swing_resolutions> bundle = net::swing_resolutions::deserialize(incoming);
		if (!bundle.has_value())
		{
			return;
		}
		// the harm is due now: the server sends each entry at its swing's impact
		constexpr double at_arrival = 0.0;
		for (const net::swing_resolution& entry : bundle->entries)
		{
#ifdef DEF_CLAUDE_TESTING
			journal_swing_resolution(entry);
#endif
			if (entry.outcome == net::swing_outcome::cancelled)
			{
				// the cancelling flinch already cut the swing short; its critical static goes with it
				m_critical_static.cancel(entry.attacker_id, entry.target_id);
				continue;
			}
			const game::entity* target = world_entity_of(entry.target_id);
			if (entry.outcome == net::swing_outcome::landed)
			{
				play_melee_impact_sounds(entry.attacker_id, target, remote_of(entry.target_id));
			}
			apply_melee_harm(entry, target, at_arrival);
		}
	}

	void in_game_screen::apply_attack_kill(std::uint32_t target_id)
	{
		if (target_id == m_player.id())
		{
			mark_local_player_dead();
			play_sound_at(m_player,
			              sound_bindings::character(sound_bindings::character_sound::dying, m_player.look().sex));
			return;
		}
		const auto found = m_remote_entities.find(target_id);
		if (found == m_remote_entities.end() || found->second.sim == nullptr || found->second.dead)
		{
			return; // gone, or already dead: its dying pose is not restarted
		}
		remote_entity& target_remote = found->second;
		game::entity& target = *target_remote.sim;
		target_remote.dead = true;
		target.start_action(target_remote.is_creature ? static_cast<std::uint8_t>(game::creature_action::dying)
		                                              : static_cast<std::uint8_t>(game::entity_action::dying));
		// the death cry: a creature's own, or the player voice for its sex
		if (target_remote.is_creature)
		{
			play_creature_sound(target_remote, sound_bindings::creature_sound::dying);
		}
		else
		{
			play_sound_at(target, sound_bindings::character(sound_bindings::character_sound::dying, target.look().sex));
		}
	}

	void in_game_screen::begin_arrow_shot(const hb::shared::net::attack_event& event, const game::entity* attacker)
	{
		// No matching ammunition: the draw plays (started by the caller), nothing flies and nothing is hit. Only
		// the shooter is told why (user, 2026-10-06). The local prediction is spent either way.
		const double release_seconds = attacker != nullptr ? arrow_release_delay(event, *attacker) : 0.0;
		// step 1 of the bow's three (draw, flight, hit taken): the draw sounds as the shot starts, ammo or not
		if (attacker != nullptr)
		{
			play_sound_at(*attacker, sound_bindings::weapon_swing(sound_bindings::weapon_class::bow));
		}
		if (event.no_ammo)
		{
			if (event.attacker_id == m_player.id())
			{
				show_local_notice("world.notice.no_arrows", status_kind::warning);
			}
			return;
		}
		if (attacker == nullptr)
		{
			return; // a shooter we do not stream draws nothing; its ranged_impact still shows on arrival
		}
		arrow_shot shot;
		shot.attacker_id = event.attacker_id;
		shot.target_id = event.target_id;
		shot.attack_type = event.attack_type;
		shot.release_seconds = release_seconds;
		m_arrow_shots.push_back(shot);
	}

	double in_game_screen::arrow_release_delay(const hb::shared::net::attack_event& event, const game::entity& shooter)
	{
		if (event.attacker_id != m_player.id())
		{
			return own_release_seconds(shooter); // a remote draw was started by this very event
		}
		// ours was predicted on the click: the oldest for this target; any older one went unanswered
		const auto match = std::find_if(m_predicted_shots.begin(), m_predicted_shots.end(),
		                                [&](const predicted_shot& shot) { return shot.target_id == event.target_id; });
		if (match == m_predicted_shots.end())
		{
			return 0.0;
		}
		const double release_seconds = std::max(0.0, match->release_in_seconds);
		m_predicted_shots.erase(m_predicted_shots.begin(), std::next(match));
		return release_seconds;
	}

	double in_game_screen::own_release_seconds(const game::entity& shooter)
	{
		const auto shot = static_cast<std::uint8_t>(game::entity_action::bow_attack);
		if (shooter.action() != shot)
		{
			return 0.0; // not drawing: loose at once
		}
		// the shared release share of the shooter's OWN shot length, less what it has played (phase x frame period)
		const double shot_seconds = shooter.action_duration(shot);
		const double frame_period_seconds =
			shot_seconds / static_cast<double>(game::timing_of(game::entity_action::bow_attack).frames_per_direction);
		const double played_seconds = shooter.animation_phase() * frame_period_seconds;
		return std::max(0.0, game::arrow_release_fraction * shot_seconds - played_seconds);
	}

	void in_game_screen::update_arrow_shots(double step_seconds)
	{
		for (predicted_shot& predicted : m_predicted_shots)
		{
			predicted.release_in_seconds -= step_seconds;
		}
		std::erase_if(m_predicted_shots, [](const predicted_shot& predicted)
		              { return predicted.release_in_seconds < -predicted_shot_expiry_seconds; });
		for (auto it = m_arrow_shots.begin(); it != m_arrow_shots.end();)
		{
			if (!it->released)
			{
				it->release_seconds -= step_seconds;
				if (it->release_seconds > 0.0)
				{
					++it;
					continue;
				}
				// the release fell inside this step: the flight already has the rest of it
				release_arrow(*it, std::clamp(-it->release_seconds, 0.0, step_seconds), step_seconds);
			}
			else
			{
				it->elapsed += step_seconds;
			}
			if (it->elapsed < it->flight_seconds)
			{
				start_flight_sound_in_reach(*it);
				const world_point ground = arrow_position(*it).ground;
				m_context.audio.set_voice_position(it->flight_voice, ground.x, ground.y);
				++it;
				continue;
			}
			m_context.audio.fade_out_and_stop(it->flight_voice, arrow_flight_land_fade_seconds);
			// landed: a hit the server already sent shows now; one still to come shows the moment it arrives
#ifdef DEF_CLAUDE_TESTING
			journal_arrow(*it, "arrow_landed");
#endif
			const arrow_shot landed = *it;
			it = m_arrow_shots.erase(it);
			if (landed.impact_received)
			{
				// after the erase: a kill can drop us to the revive flow, which must not find a stale shot
				show_arrow_hit(landed.attacker_id, landed.target_id, landed.hit, landed.damage, landed.killed);
			}
		}
	}

	void in_game_screen::release_arrow(arrow_shot& shot, double overshoot_seconds, double step_seconds)
	{
		shot.released = true;
		shot.elapsed = overshoot_seconds;
		const game::entity* shooter = world_entity_of(shot.attacker_id);
		const game::entity* target = world_entity_of(shot.target_id);
		if (shooter != nullptr)
		{
			// a critical shot adds the exertion voice over the release, as a critical swing does
			if (shot.attack_type == attack_type_critical)
			{
				play_sound_at(*shooter, sound_bindings::character(sound_bindings::character_sound::critical,
				                                                  shooter->look().sex));
			}
		}
		if (shooter == nullptr || target == nullptr)
		{
			if (shooter != nullptr)
			{
				play_sound_at(*shooter, sound_bindings::character_misc(arrow_flight_sound_name));
			}
			return; // an end is not streamed to us: nothing to draw, so it lands at once (flight 0)
		}
		// straight from the release point to the hit point, turned once for the whole flight (user: "No arching")
		shot.from_ground = entity_render_center(*shooter, 0.0, tile_pixels);
		shot.to_ground = entity_render_center(*target, 0.0, tile_pixels);
		// silhouette_top is the head's offset above the feet (negative), measured on each body's own art
		shot.from_lift = m_hitmask.silhouette_top(*shooter, world_entity_is_player(shot.attacker_id)) *
		                 arrow_release_height_fraction;
		shot.to_lift =
			m_hitmask.silhouette_top(*target, world_entity_is_player(shot.target_id)) * arrow_hit_height_fraction;
		const double dx = shot.to_ground.x - shot.from_ground.x;
		const double dy = (shot.to_ground.y + shot.to_lift) - (shot.from_ground.y + shot.from_lift);
		shot.angle_degrees = std::atan2(dy, dx) * degrees_per_radian;
		// the server's own flight rule over the same tiles, so the arrow lands as the hit is applied
		shot.flight_seconds = game::arrow_flight_ms(target->tile_x() - shooter->tile_x(),
		                                            target->tile_y() - shooter->tile_y()) /
		                      units::milliseconds_per_second;
		// step 2: the arrow flying, from where the arrow is now (or once it comes within reach); it moves with it
		start_flight_sound_in_reach(shot);
		// HB-0365 for arrows: a critical shot's static flies WITH the arrow - from now, on its line, over its flight
		if (shot.attack_type == attack_type_critical)
		{
			critical_static::body from_body;
			critical_static::body to_body;
			if (locate_critical_body(shot.attacker_id, 0.0, from_body) &&
			    locate_critical_body(shot.target_id, 0.0, to_body))
			{
				const world_point from_point{shot.from_ground.x, shot.from_ground.y + shot.from_lift};
				const world_point to_point{shot.to_ground.x, shot.to_ground.y + shot.to_lift};
				// one clock with the arrow: this update's later critical_static advance(step) ages it by the overshoot
				m_critical_static.start_riding(shot.attacker_id, shot.target_id, from_body, to_body, from_point,
				                               to_point, step_seconds - overshoot_seconds, shot.flight_seconds);
			}
		}
#ifdef DEF_CLAUDE_TESTING
		journal_arrow(shot, "arrow_released");
#endif
	}

	void in_game_screen::start_flight_sound_in_reach(arrow_shot& shot)
	{
		if (shot.flight_sound_tried)
		{
			return;
		}
		const std::string_view flight_sound = sound_bindings::character_misc(arrow_flight_sound_name);
		const world_point ground = arrow_position(shot).ground;
		if (!m_context.audio.within_reach(flight_sound, ground.x, ground.y))
		{
			return; // still beyond hearing: no voice spent yet
		}
		shot.flight_sound_tried = true;
		shot.flight_voice = m_context.audio.play_stoppable(flight_sound, ground.x, ground.y, shot.attacker_id);
	}

	void in_game_screen::handle_ranged_impact(const hb::shared::net::ranged_impact& impact)
	{
		// HB-0354: a surviving victim is staggered on the server from now
		if (impact.target_id == m_player.id() && impact.damage > 0 && impact.killed == 0)
		{
			note_local_stagger();
		}
		// the oldest shot of this pair still in flight (or still drawing) takes it, shown as that arrow lands
		const auto waiting = std::find_if(m_arrow_shots.begin(), m_arrow_shots.end(), [&](const arrow_shot& shot)
		{
			return shot.attacker_id == impact.attacker_id && shot.target_id == impact.target_id &&
			       !shot.impact_received;
		});
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_entity, "ranged_impact", [&](journal_fields& fields)
		{
			fields.add("attacker_id", impact.attacker_id)
				.add("target_id", impact.target_id)
				.add("hit", impact.hit == hb::shared::net::attack_hit_landed)
				.add("evaded", impact.hit == hb::shared::net::attack_hit_evaded)
				.add("dodged", impact.hit == hb::shared::net::attack_hit_dodged)
				.add("blocked", impact.hit == hb::shared::net::attack_hit_blocked)
				.add("killed", impact.killed != 0)
				.add("damage", static_cast<int>(impact.damage))
				.add("held_for_arrow", waiting != m_arrow_shots.end());
		});
#endif
		if (waiting != m_arrow_shots.end())
		{
			waiting->impact_received = true;
			waiting->hit = impact.hit;
			waiting->damage = impact.damage;
			waiting->killed = impact.killed != 0;
			return;
		}
		show_arrow_hit(impact.attacker_id, impact.target_id, impact.hit, impact.damage, impact.killed != 0);
	}

	void in_game_screen::show_arrow_hit(std::uint32_t attacker_id, std::uint32_t target_id, std::uint8_t hit,
	                                    std::int32_t damage, bool killed)
	{
		const bool local_is_involved = readout_is_local(attacker_id, target_id);
		if (const game::entity* target = world_entity_of(target_id); target != nullptr)
		{
			if (hit == hb::shared::net::attack_hit_landed)
			{
				if (damage > 0)
				{
					// the arrow's own strike now; the pain voice follows the flinch a frame later (pending_impact)
					play_sound_at(*target, sound_bindings::weapon_hit(sound_bindings::weapon_class::bow));
					pending_impact impact{target_id, damage, 0.0, local_is_involved};
					impact.voice_after_flinch = true;
					m_pending_impacts.push_back(std::move(impact));
				}
				else
				{
					// no damage, no flinch: strike and voice together, as a swing sounds
					play_impact_sounds(sound_bindings::weapon_class::bow, *target, remote_of(target_id));
				}
			}
			else if (hit == hb::shared::net::attack_hit_evaded)
			{
				pending_impact impact;
				impact.target_id = target_id;
				mark_evaded(impact, evade_source::melee, local_is_involved);
				m_pending_impacts.push_back(impact);
			}
			else if (hit == hb::shared::net::attack_hit_dodged)
			{
				queue_combat_word(target_id, miss_word_line, 0.0, local_is_involved);
			}
			else if (hit == hb::shared::net::attack_hit_blocked)
			{
				queue_combat_word(target_id, blocked_word_line, 0.0, true);
			}
		}
		if (killed)
		{
			apply_attack_kill(target_id);
		}
	}

	bool in_game_screen::ensure_arrow_sprite()
	{
		if (!m_arrow_sprite_tried)
		{
			m_arrow_sprite_tried = true; // one attempt: a missing sheet logs once, then arrows fly unseen
			load_arrow_sprite();
		}
		return m_arrow_sprite != nullptr;
	}

	void in_game_screen::draw_arrow_shot(renderer& target, const arrow_shot& shot)
	{
		if (!ensure_arrow_sprite() || shot.flight_seconds <= 0.0)
		{
			return;
		}
		const world_point air = arrow_position(shot).air;
		// scale-ok: a dense source that scales with the world (ui-kit.md sect. 14), reduced by the sharp resample
		static_cast<void>(m_arrow_sprite->draw_resized_rotated(target, 0, m_camera.to_screen_x(air.x),
		                                                       m_camera.to_screen_y(air.y), arrow_drawn_length_pixels,
		                                                       m_arrow_drawn_height, shot.angle_degrees));
	}

	void in_game_screen::draw_arrow_shadow(renderer& target, const arrow_shot& shot,
	                                       const shadow_projection& projection)
	{
		if (projection.strength <= 0.0f || shot.flight_seconds <= 0.0 || !ensure_arrow_sprite()
		    || m_arrow_shadow_sheet == nullptr)
		{
			return;
		}
		// a lift is screen-up (negative); the projection is per unit of height ABOVE the ground
		const auto shadow_of = [&projection](const world_point& ground, double lift)
		{
			const double height = -lift;
			return world_point{ground.x + height * projection.x_per_height,
			                   ground.y + height * projection.y_per_height};
		};
		const arrow_point now = arrow_position(shot);
		const world_point centre = shadow_of(now.ground, now.air.y - now.ground.y);
		// the shadow runs along its OWN track (the ground path plus the falling height), not the arrow's screen angle
		const world_point track_from = shadow_of(shot.from_ground, shot.from_lift);
		const world_point track_to = shadow_of(shot.to_ground, shot.to_lift);
		const double track_x = track_to.x - track_from.x;
		const double track_y = track_to.y - track_from.y;
		const double angle = (track_x != 0.0 || track_y != 0.0) ? std::atan2(track_y, track_x)
		                                                        : shot.angle_degrees / degrees_per_radian;
		const double cos_a = std::cos(angle);
		const double sin_a = std::sin(angle);
		const double half_length = arrow_drawn_length_pixels / 2.0;
		const double half_height = m_arrow_drawn_height / 2.0;
		const std::array<double, quad_corner_count> local_x{-half_length, half_length, half_length, -half_length};
		const std::array<double, quad_corner_count> local_y{-half_height, -half_height, half_height, half_height};
		const double screen_x = m_camera.to_screen_x(centre.x);
		const double screen_y = m_camera.to_screen_y(centre.y);
		quad_corners xs{};
		quad_corners ys{};
		for (std::size_t c = 0; c < quad_corner_count; ++c)
		{
			xs[c] = static_cast<float>(screen_x + local_x[c] * cos_a - local_y[c] * sin_a);
			ys[c] = static_cast<float>(screen_y + local_x[c] * sin_a + local_y[c] * cos_a);
		}
		// black at shadow darkness x projection strength, exactly as a raised effect's silhouette
		const auto alpha = static_cast<std::uint8_t>(std::lround(
			std::clamp(projection.strength, 0.0f, 1.0f) * shadow_darkness * static_cast<float>(channel_max)));
		const hb::shared::sprite_sheet::sprite_frame frame = m_arrow_sprite->get_frame(0);
		// scale-ok: a shadow silhouette sampled NEAREST from the dense sheet, the arrow's own turn filter
		target.draw_quad(*m_arrow_shadow_sheet, rect{frame.x, frame.y, frame.width, frame.height}, xs, ys,
		                 ui_colors::at_alpha(world_colors::silhouette_black, alpha));
	}

	in_game_screen::arrow_point in_game_screen::arrow_position(const arrow_shot& shot)
	{
		// straight from end to end, the lift blending from the release height to the hit height
		const double t = shot.flight_seconds > 0.0 ? std::clamp(shot.elapsed / shot.flight_seconds, 0.0, 1.0) : 1.0;
		arrow_point point;
		point.ground.x = shot.from_ground.x + (shot.to_ground.x - shot.from_ground.x) * t;
		point.ground.y = shot.from_ground.y + (shot.to_ground.y - shot.from_ground.y) * t;
		point.air.x = point.ground.x;
		point.air.y = point.ground.y + shot.from_lift + (shot.to_lift - shot.from_lift) * t;
		return point;
	}

	void in_game_screen::load_arrow_sprite()
	{
		loaded_sprite source = m_context.archives.load_sprite(arrow_sprite_path);
		if (source.empty() || source.frames.empty())
		{
			hb::log::warning("arrow sprite '{}' missing - arrows fly unseen", arrow_sprite_path);
			return;
		}
		std::unique_ptr<texture> sheet =
			m_context.target.create_texture(source.rgba.data(), source.width, source.height, false);
		// NEAREST, like the arrow's own turn: the shadow quad samples the dense sheet directly
		m_arrow_shadow_sheet = m_context.target.create_texture(source.rgba.data(), source.width, source.height, false);
		m_arrow_sprite =
			std::make_unique<sprite>(std::string(arrow_sprite_path), std::move(sheet), std::move(source.frames));
		m_arrow_sprite->enable_sharp(std::move(source.rgba), source.width, source.height, m_context.resampler);
		// the art keeps its own proportions at the drawn length; measured once
		const hb::shared::sprite_sheet::sprite_frame frame = m_arrow_sprite->get_frame(0);
		m_arrow_drawn_height = std::max(1, static_cast<int>(std::lround(static_cast<double>(arrow_drawn_length_pixels) *
		                                                                frame.height /
		                                                                std::max(1, static_cast<int>(frame.width)))));
	}

	bool in_game_screen::npc_interactable(const remote_entity& remote) const
	{
		if (!remote.is_creature || remote.dead || remote.creature_id == 0 || remote.client_only)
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

	bool in_game_screen::npc_shows_interaction_indicator(const remote_entity& remote) const
	{
		// the cheap per-offering test first; the relationship check only for an NPC that has one waiting
		for (const hb::shared::net::npc_offering_row& offering : m_context.content.offerings_of(remote.creature_id))
		{
			if (optional_interest_waiting(static_cast<game::offering_kind>(offering.kind)))
			{
				return npc_interactable(remote);
			}
		}
		return false;
	}

	bool in_game_screen::optional_interest_waiting(game::offering_kind kind) const
	{
		// HB-0636: a later optional point of interest adds its kind here; quest status uses its own icons
		if (kind == game::offering_kind::path_choice)
		{
			return m_archetype_id == 0; // HB-0629: open until the character chooses a path
		}
		return false;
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
		m_strike_object_id = 0; // HB-0645: and any resource strike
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

	void in_game_screen::send_npc_interact_request(std::uint32_t npc_ucid)
	{
		if (!m_networked)
		{
			return; // conversations are server-run; a local test has no server to answer
		}
		hb::shared::net::npc_interact_request request;
		request.npc_ucid = npc_ucid;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_npc_offering_request(std::uint32_t npc_ucid, std::uint32_t offering_id)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::npc_offering_request request;
		request.npc_ucid = npc_ucid;
		request.offering_id = offering_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::ask_citizenship(std::uint32_t npc_ucid, std::uint32_t offering_id)
	{
		// the hall's town comes from its map on the server, so the question names no town; the granted line does
		m_citizenship_npc_ucid = npc_ucid;
		m_citizenship_offering_id = offering_id;
		m_dialogs.open(dialog_id::citizenship_confirm);
		if (auto* confirm = m_dialogs.find_as<yes_no_dialog>(dialog_id::citizenship_confirm))
		{
			confirm->set_message(std::string(lang::get("npc.citizenship_confirm")));
		}
	}

	void in_game_screen::on_citizenship_confirm(bool confirmed)
	{
		if (confirmed && m_citizenship_npc_ucid != 0)
		{
			send_npc_offering_request(m_citizenship_npc_ucid, m_citizenship_offering_id);
		}
		m_citizenship_npc_ucid = 0;
		m_citizenship_offering_id = 0;
	}

	void in_game_screen::ask_engagement(std::uint32_t npc_ucid, std::uint32_t offering_id)
	{
		m_engagement_npc_ucid = npc_ucid;
		m_engagement_offering_id = offering_id;
		m_dialogs.open(dialog_id::engagement_confirm);
		if (auto* confirm = m_dialogs.find_as<yes_no_dialog>(dialog_id::engagement_confirm))
		{
			const bool combatant = m_player.get_engagement() == hb::shared::game::engagement::combatant;
			confirm->set_message(std::string(lang::get(combatant ? "npc.engagement_confirm_return"
			                                                     : "npc.engagement_confirm_enlist")));
		}
	}

	void in_game_screen::on_engagement_confirm(bool confirmed)
	{
		if (confirmed && m_engagement_npc_ucid != 0)
		{
			send_npc_offering_request(m_engagement_npc_ucid, m_engagement_offering_id);
		}
		m_engagement_npc_ucid = 0;
		m_engagement_offering_id = 0;
	}

	void in_game_screen::report_citizenship()
	{
		// the granted notice and the new faction may land in either order; the line waits for both
		if (!m_citizenship_granted_pending ||
		    m_context.wearer_faction == static_cast<int>(hb::shared::game::faction::traveler))
		{
			return;
		}
		m_citizenship_granted_pending = false;
		const std::string_view town_id = m_context.wearer_faction == static_cast<int>(hb::shared::game::faction::aresden)
		                                     ? "world.faction.aresden"
		                                     : "world.faction.elvine";
		m_status_feed.push(status_kind::progress, "feed.citizenship_granted", {std::string(lang::get(town_id))});
	}

	void in_game_screen::send_npc_choice_request(std::uint32_t npc_ucid, std::uint32_t choice_id)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::npc_choice_request request;
		request.npc_ucid = npc_ucid;
		request.choice_id = choice_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_npc_leave_request(std::uint32_t npc_ucid)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::npc_leave_request request;
		request.npc_ucid = npc_ucid;
		m_connection.queue(request.serialize());
	}
} // namespace hb::client
