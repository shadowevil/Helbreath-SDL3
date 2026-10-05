#include "in_game_screen.h"

#include "content_cache.h"
#include "sprite.h"

#include "shared/game/dialogue.h"
#include "shared/game/entity_action.h" // post_action_move_hold_seconds, shared with the server
#include "shared/game/relationship.h"
#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"

#include <cmath>
#include <cstdint>
#include <limits>

// The in-game screen's interaction: picking, the cursor, held actions, attacks, pickup and NPC talk.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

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
} // namespace hb::client
