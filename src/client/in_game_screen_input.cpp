#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "dialogs.h"
#include "game_settings.h"
#include "graphics_settings.h"
#include "sprite.h"

#include "shared/game/tile_geometry.h"
#include "shared/util/log.h"

#include <cstdint>
#include <utility> // std::exchange

// The in-game screen's input: the event handler, HUD presses and held-button release.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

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

	void in_game_screen::toggle_safe_attack()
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
		                                             : "world.local_notice.safe_attack_off",
		                  status_kind::info);
		hb::log::info("safe attack mode {}", m_context.game.safe_attack ? "on" : "off");
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "safe_attack_changed",
		               [this](journal_fields& fields)
		               { fields.add("safe_attack", m_context.game.safe_attack); });
#endif
	}

	bool in_game_screen::handle_hud_press(const event& incoming)
	{
		// A press on the HUD bar is consumed; the stance button toggles, a grid cell opens its window.
		if (incoming.type != event_type::mouse_button_down
		    || (incoming.button != mouse_button::left && incoming.button != mouse_button::right))
		{
			return false;
		}
		// HB-0605: the mail icon over the bar is a HUD control too; its press is taken (it only informs), never a walk
		if (m_mail_icon_rect.width > 0 && m_mail_icon_rect.contains(incoming.x, incoming.y))
		{
			return true;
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
					toggle_stance();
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
				else if (cell == hud_skills_cell)
				{
					m_dialogs.toggle(dialog_id::skills);
				}
				else if (cell == hud_chat_cell)
				{
					m_dialogs.toggle(dialog_id::chat);
				}
			}
		}
		else if (hud_stance_rect().contains(hud_px, hud_py))
		{
			// right-click on the combat button flips safe mode (HB-0426)
			m_context.audio.play_ui_click();
			toggle_safe_attack();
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
			m_cast_aim_held = false; // HB-0447: a press let go before the ready aims nothing
			m_tap_ring_owed = false; // HB-0400: a gated press released before it walked shows no ring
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

	void in_game_screen::take_press(const event& incoming, press_owner owner)
	{
		const auto index = static_cast<std::size_t>(incoming.button);
		if (incoming.type == event_type::mouse_button_down && index < m_press_owner.size())
		{
			m_press_owner[index] = owner;
		}
	}

	bool in_game_screen::route_owned_release(const event& incoming)
	{
		const auto index = static_cast<std::size_t>(incoming.button);
		if (incoming.type != event_type::mouse_button_up || index >= m_press_owner.size())
		{
			return false;
		}
		const press_owner owner = std::exchange(m_press_owner[index], press_owner::world);
		switch (owner)
		{
		case press_owner::dialogs:
			m_dialogs.handle_event(incoming, m_context);
			return true;
		case press_owner::chat:
			m_chat.handle_event(incoming);
			return true;
		case press_owner::npc_bar:
			m_npc_bar.handle_event(incoming);
			return true;
		case press_owner::hud:
			return true; // the bar acts on the press; its pressed art was cleared with the held state
		case press_owner::world:
		default:
			return false;
		}
	}

	void in_game_screen::cancel_layer_presses()
	{
		for (press_owner& owner : m_press_owner)
		{
			if (owner == press_owner::chat || owner == press_owner::npc_bar)
			{
				owner = press_owner::world;
			}
		}
		m_chat.cancel_press();
		m_npc_bar.cancel_press();
	}

	void in_game_screen::handle_event(const event& incoming)
	{
		// A release clears its button's held state FIRST, whoever consumes it below: a world press whose release a
		// window ate (the big map, HB-0362) used to leave the button held and the player walking after the cursor.
		release_held_button(incoming);
		// HB-0612: a left press anywhere outside the chat dialog's input and its open lists blurs it, text kept
		if (chat_dialog* chat = m_dialogs.find_as<chat_dialog>(dialog_id::chat); chat != nullptr)
		{
			chat->blur_on_outside_press(m_context, incoming);
		}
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
		// HB-0618: a press a window took and dragged out over the world is released to that window, never the world
		take_press(incoming, press_owner::world);
		if (m_phase == phase::entered && route_owned_release(incoming))
		{
			return;
		}
		// Hit-test order follows draw order: the bar's press outranks normal windows, but not a modal,
		// a capturing window or a live item drag (measured 2026-09-06: a window over the bar ate its clicks),
		// nor a window drawn over the bar because it is too tall to fit above it (HB-0286).
		// HB-0597: an armed dye owns Escape, right-click and a left-click on an item, ahead of every normal window;
		// a modal, a capturing window and a live drag answer first (Escape closes the modal, not the pick)
		if (m_dye_tool_guid != 0 && !m_dialogs.has_modal() && !m_dialogs.any_capturing() &&
		    !m_dialogs.broker().active() && handle_dye_target_event(incoming))
		{
			take_press(incoming, press_owner::dialogs);
			return;
		}
		if (m_phase == phase::entered && !m_dialogs.has_modal() && !m_dialogs.any_capturing()
		    && !m_dialogs.broker().active() && !m_dialogs.covers_bar_at_cursor(m_context)
		    && handle_hud_press(incoming))
		{
			take_press(incoming, press_owner::hud);
			return;
		}
		// HB-0612: the chat dialog's focused input owns Escape ahead of the window close, as the input line does (the
		// emoji list first, then the line is put away); a second Escape then closes the window. Only while the chat
		// dialog is the window Escape would reach, its chat page showing: a window above it keeps its Escape.
		if (m_phase == phase::entered && incoming.type == event_type::key_down && incoming.key == key_code::escape &&
		    !m_dialogs.has_modal() && !m_dialogs.broker().active() && m_dialogs.is_front_dismissable(dialog_id::chat) &&
		    m_chat.attached_input_open() && m_chat.attached_input_showing() && m_chat.handle_attached_event(incoming))
		{
			return;
		}
		// Every window is a dialog in the manager: a modal owns every event; Escape closes the top-most
		// dismissable window first.
		if (m_dialogs.handle_event(incoming, m_context))
		{
			take_press(incoming, press_owner::dialogs);
			return;
		}
		// an armed dye's left-click on no item neither walks nor attacks; the pick stays armed
		if (m_dye_tool_guid != 0 && incoming.type == event_type::mouse_button_down &&
		    incoming.button == mouse_button::left)
		{
			return;
		}
		// Chat next, before every world hotkey: an open input line owns the keyboard (spells.md 4.50 item 6).
		if (m_phase == phase::entered && m_chat.handle_event(incoming))
		{
			take_press(incoming, press_owner::chat);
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
		// Ctrl+R latches running (the original's toggle), taking effect at the next step; saved between sessions.
		if (incoming.type == event_type::key_down && incoming.key == key_code::r && incoming.ctrl)
		{
			m_context.game.run_toggle = !m_context.game.run_toggle;
			if (m_context.persist_game_settings)
			{
				m_context.persist_game_settings();
			}
			hb::log::info("run toggle {}", m_context.game.run_toggle ? "on" : "off");
			return;
		}
		// Home latches safe attack mode (HB-0426; it was Ctrl+A); it starts off (user, 2026-09-08).
		if (incoming.type == event_type::key_down && incoming.key == key_code::home)
		{
			toggle_safe_attack();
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
		// Tab asks the server for the other stance and renders its broadcast; an auto-repeat is not a new press.
		if (incoming.type == event_type::key_down && incoming.key == key_code::tab && !incoming.repeat)
		{
			toggle_stance();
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
			case key_code::left:
				m_camera.pan_free(-free_cam_pan_pixels, 0.0);
				break;
			case key_code::right:
				m_camera.pan_free(free_cam_pan_pixels, 0.0);
				break;
			case key_code::up:
				m_camera.pan_free(0.0, -free_cam_pan_pixels);
				break;
			case key_code::down:
				m_camera.pan_free(0.0, free_cam_pan_pixels);
				break;
			default:
				break;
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
			take_press(incoming, press_owner::npc_bar);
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
			// ignored until the wind-up is over (HB-0447). AIM NEVER WALKS (user, HB-0398): the press is the spell's, so it does not
			// arm the held-button follow; the player walks only after releasing and pressing again.
			if (!m_cast_spell_id.empty())
			{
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
			// HB-0497: a ground label takes the click over the world under it and walks to its own item's tile
			// (the nudged plate still names that tile); the same move a click on the tile issues
			if (const placed_label* label = ground_label_at(incoming.x, incoming.y); label != nullptr)
			{
				issue_move_to(label->tile_x, label->tile_y);
				return;
			}
			m_left_held = true; // arm the held-action follow (update_held_left_action re-selects the mode by cursor)
			// What you click is what you see: the pick first, and self-pickup only where our sprite is on top.
			cursor_pick hit = pick_at(incoming.x, incoming.y);
			self_pick self = self_pick_at(incoming.x, incoming.y, hit);
			reveal_under_self(incoming.x, incoming.y, hit, self);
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
				m_tap_ring_owed = true; // HB-0400: the held follow's first walk shows this press's ring
#ifdef DEF_CLAUDE_TESTING
				journal_move_gated(gate, "click");
#endif
				return;
			}
			m_repath_timer_seconds = 0.0;
			m_tap_ring_owed = false;
			issue_move_to(target.x, target.y);
			// HB-0400: a walk click shows its ring where it landed; a stop, a refusal or a lock shows none
			if (walk_ordered_to(target))
			{
				spawn_tap_ring(incoming.x, incoming.y);
			}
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
			cursor_pick right_hit = pick_at(incoming.x, incoming.y);
			self_pick right_self = self_pick_at(incoming.x, incoming.y, right_hit);
			reveal_under_self(incoming.x, incoming.y, right_hit, right_self);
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
} // namespace hb::client
