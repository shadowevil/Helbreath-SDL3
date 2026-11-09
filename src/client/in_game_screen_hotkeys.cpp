#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "chat_dialog.h"
#include "client_logistics.h" // the client data folder the profile lives under
#include "content_cache.h"
#include "dialogs.h"
#include "game_settings.h"
#include "graphics_settings.h"

#include "shared/util/log.h"

#include <string>
#include <utility> // std::exchange

// HB-0633: the in-game hotkeys - the held-key table, the release dispatch and each bound action.
// Members declared in in_game_screen.h; the binding table itself is keybindings.h.

namespace hb::client
{
	namespace game = hb::shared::game;

	void in_game_screen::release_all_keys()
	{
		// a key whose release the client will never see (focus left, a modal took the keyboard) must not stay held
		m_keys_down.fill(false);
		m_armed_release.fill(std::nullopt);
	}

	bool in_game_screen::typing() const
	{
		return m_chat.input_open() || m_chat.attached_input_open();
	}

	void in_game_screen::track_key_state(const event& incoming)
	{
		if (incoming.type == event_type::focus_lost)
		{
			release_all_keys();
			return;
		}
		if (incoming.type != event_type::key_down && incoming.type != event_type::key_up)
		{
			return;
		}
		const auto index = static_cast<std::size_t>(incoming.key);
		if (index >= m_keys_down.size())
		{
			return;
		}
		m_keys_down[index] = incoming.type == event_type::key_down;
		if (incoming.type == event_type::key_down && !incoming.repeat)
		{
			m_armed_release[index].reset(); // a fresh press arms anew below, or not at all if something else took it
		}
	}

	bool in_game_screen::handle_hotkey_event(const event& incoming)
	{
		const auto index = static_cast<std::size_t>(incoming.key);
		if (index >= m_armed_release.size())
		{
			return false;
		}
		if (incoming.type == event_type::key_down)
		{
			// a press only arms its action; it fires on the release (an auto-repeat is not a new press)
			const std::optional<input_action> action =
				m_context.game.hotkeys.release_action_for(combo_of_event(incoming));
			if (!action.has_value())
			{
				return false;
			}
			if (!incoming.repeat)
			{
				m_armed_release[index] = action;
			}
			return true;
		}
		if (incoming.type != event_type::key_up)
		{
			return false;
		}
		// while the player types, a release fires nothing: a key pressed before chat opened is let go unfired
		if (typing() || m_dialogs.has_modal())
		{
			m_armed_release.fill(std::nullopt);
			return false;
		}
		const std::optional<input_action> armed = std::exchange(m_armed_release[index], std::nullopt);
		if (!armed.has_value())
		{
			return false;
		}
		// only an entered world runs actions; the stance and safe-mode toggles worked before entry and still do
		if (m_phase != phase::entered && *armed != input_action::combat_mode && *armed != input_action::safe_mode)
		{
			return true;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::ui_button, "hotkey", [&armed](journal_fields& fields)
		               { fields.add("action", def_of(*armed).name); });
#endif
		run_action(*armed);
		return true;
	}

	bool in_game_screen::action_held(input_action action) const
	{
		// while the player types, every key belongs to chat, a held one included (HB-0633)
		if (typing())
		{
			return false;
		}
		const input_modifiers modifiers{m_context.shift_down, m_context.ctrl_down, m_context.alt_down};
		return combo_held(m_context.game.hotkeys.combo_of(action), modifiers, m_keys_down);
	}

	void in_game_screen::run_action(input_action action)
	{
		switch (action)
		{
		case input_action::combat_mode:
			toggle_stance();
			break;
		case input_action::safe_mode:
			toggle_safe_attack();
			break;
		case input_action::toggle_run:
			toggle_run_latch();
			break;
		case input_action::health_potion:
			use_quick_potion(game::item_effect::heal, "hotkeys.notice_no_health_potion");
			break;
		case input_action::mana_potion:
			use_quick_potion(game::item_effect::restore_mana, "hotkeys.notice_no_mana_potion");
			break;
		case input_action::stamina_potion:
			use_quick_potion(game::item_effect::restore_stamina, "hotkeys.notice_no_stamina_potion");
			break;
		case input_action::spell_slot_1:
		case input_action::spell_slot_2:
		case input_action::spell_slot_3:
			cast_spell_slot(static_cast<int>(action) - static_cast<int>(input_action::spell_slot_1));
			break;
		case input_action::save_spell_slot_1:
		case input_action::save_spell_slot_2:
		case input_action::save_spell_slot_3:
			save_spell_slot(static_cast<int>(action) - static_cast<int>(input_action::save_spell_slot_1));
			break;
		case input_action::recast_spell:
			recast_last_spell();
			break;
		case input_action::inventory:
			m_dialogs.toggle(dialog_id::inventory);
			break;
		case input_action::character:
			m_dialogs.toggle(dialog_id::character_sheet);
			break;
		case input_action::spellbook:
			m_dialogs.toggle(dialog_id::spell_book);
			break;
		case input_action::mini_map:
			toggle_minimap_shown();
			break;
		case input_action::big_map:
			m_dialogs.toggle(dialog_id::big_map);
			break;
		case input_action::friends:
			toggle_friends();
			break;
		case input_action::settings:
			m_dialogs.toggle(dialog_id::settings);
			break;
		case input_action::cycle_shadows:
			cycle_shadow_mode();
			break;
		case input_action::minimap_zoom_in:
			zoom_minimap(1);
			break;
		case input_action::minimap_zoom_out:
			zoom_minimap(-1);
			break;
		case input_action::fishing_strike:
			strike_fishing(); // with a line out the press already struck (handle_fishing_event); a no-op otherwise
			break;
		case input_action::special_ability:
			request_special_ability();
			break;
		default:
#ifdef DEF_CLAUDE_TESTING
			run_debug_action(action);
#endif
			break; // the hold actions never arrive here
		}
	}

	void in_game_screen::toggle_run_latch()
	{
		// latches running (the original's toggle), taking effect at the next step; saved between sessions
		m_context.game.run_toggle = !m_context.game.run_toggle;
		if (m_context.persist_game_settings)
		{
			m_context.persist_game_settings();
		}
	}

	void in_game_screen::toggle_minimap_shown()
	{
		// a persisted Game setting; update() reconciles the actual window
		m_context.game.show_minimap = !m_context.game.show_minimap;
		if (m_context.persist_game_settings)
		{
			m_context.persist_game_settings();
		}
	}

	void in_game_screen::cycle_shadow_mode()
	{
		// casters rebuild lazily on their next draw
		const shadow_mode next = next_shadow_mode(m_context.graphics.shadow);
		m_context.graphics.shadow = next;
		m_context.persist_graphics_settings();
		m_shadow_label_seconds = shadow_label_seconds;
		hb::log::info("{}", shadow_mode_label(next));
	}

	void in_game_screen::zoom_minimap(int steps)
	{
		if (m_minimap.is_empty())
		{
			return; // this map has no minimap
		}
		m_minimap.cycle_zoom(steps);
		m_context.game.debug_minimap_zoom = static_cast<int>(m_minimap.zoom());
	}

	void in_game_screen::toggle_friends()
	{
		// the Social tab of the chat window: open it there, switch to it, or close it when it already shows
		chat_dialog* chat = m_dialogs.find_as<chat_dialog>(dialog_id::chat);
		if (chat != nullptr && chat->showing_social())
		{
			m_dialogs.toggle(dialog_id::chat);
			return;
		}
		if (chat == nullptr)
		{
			m_dialogs.open(dialog_id::chat);
			chat = m_dialogs.find_as<chat_dialog>(dialog_id::chat);
		}
		if (chat != nullptr)
		{
			chat->select_tab(chat_dialog::social_page_index());
		}
	}

	void in_game_screen::use_quick_potion(game::item_effect kind, std::string_view none_notice)
	{
		if (m_player_dead || !m_networked)
		{
			return;
		}
		// the server's own use-item path: the first bag item whose use effect matches, as a click on it would
		for (const panel_item& item : m_owned_items)
		{
			// a stack with every unit held is passed over for the next one (HB-0834)
			if (item.item_type != static_cast<int>(game::item_type::consumable)
			    || m_dialogs.broker().reservations().disabled(item.row_id, item.quantity))
			{
				continue;
			}
			for (const std::uint16_t effect_id : item.effect_ids)
			{
				const hb::shared::net::item_effect_cache_row* effect =
					effect_id != game::no_item_effect ? m_context.content.item_effect_of(effect_id) : nullptr;
				if (effect != nullptr && static_cast<game::item_effect>(effect->kind) == kind)
				{
					send_use_item(item.row_id);
					return;
				}
			}
		}
		show_local_notice(none_notice, status_kind::warning);
	}

	void in_game_screen::load_spell_slots(std::uint32_t character_id, std::string_view character_name)
	{
		m_profile.open(client_logistics::client_data_directory(), character_id, character_name);
		m_spell_slots = m_profile.slots(); // all empty for id 0
	}

	void in_game_screen::cast_spell_slot(int slot)
	{
		const std::uint16_t spell_id = m_spell_slots[static_cast<std::size_t>(slot)];
		const hb::shared::net::spell_cache_row* row =
			spell_id != 0 ? m_context.content.spell_of(spell_id) : nullptr;
		// a spell the character no longer knows reads as an empty slot
		if (row == nullptr || !knows_spell(spell_id))
		{
			m_status_feed.push(status_kind::warning, "hotkeys.notice_slot_empty", {std::to_string(slot + 1)});
			return;
		}
		if (!m_player_dead)
		{
			arm_spell(spell_arm{row->display_id, spell_id}); // the book's own cast flow: arm, then the next click aims
		}
	}

	void in_game_screen::save_spell_slot(int slot)
	{
		// only a server spell can be saved (a dev effect fixture has no id)
		if (!m_last_spell.has_value() || m_last_spell->spell_id == 0)
		{
			show_local_notice("hotkeys.notice_no_last_spell", status_kind::warning);
			return;
		}
		m_spell_slots[static_cast<std::size_t>(slot)] = m_last_spell->spell_id;
		m_profile.set_slots(m_spell_slots);
		m_status_feed.push(status_kind::info, "hotkeys.notice_slot_saved", {std::to_string(slot + 1)});
	}

	void in_game_screen::recast_last_spell()
	{
		if (!m_last_spell.has_value())
		{
			show_local_notice("hotkeys.notice_no_last_spell", status_kind::warning);
			return;
		}
		if (!m_player_dead)
		{
			arm_spell(*m_last_spell);
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void in_game_screen::run_debug_action(input_action action)
	{
		// the dev view toggles flip the live game_settings (the Settings Debug tab drives the same fields); the
		// effects with side effects - free-cam attach/detach, camera zoom - are applied in update()'s sync
		game_settings& dev = m_context.game;
		switch (action)
		{
		case input_action::debug_camera_zoom:
		{
			// steps the dev camera zoom out a quarter, wrapping; never persisted
			float next = dev.debug_camera_zoom + camera_zoom_step;
			if (next > max_camera_zoom + camera_zoom_step / 2.0f)
			{
				next = min_camera_zoom; // past 4x-area: wrap around to the close-up view
			}
			dev.debug_camera_zoom = next;
			hb::log::info("camera zoom {:.2f}x (dev, not persisted)", next);
			break;
		}
		case input_action::debug_grid:
			dev.debug_grid = !dev.debug_grid;
			break;
		case input_action::debug_overview:
			dev.debug_overview = !dev.debug_overview;
			break;
		case input_action::debug_path:
			dev.debug_path = !dev.debug_path;
			break;
		case input_action::debug_tints:
			dev.debug_tints = !dev.debug_tints;
			break;
		case input_action::debug_free_cam:
			dev.debug_free_cam = !dev.debug_free_cam;
			break;
		case input_action::debug_teleport_editor:
			dev.debug_teleport_editor = !dev.debug_teleport_editor;
			break;
		default:
			break;
		}
	}
#endif

} // namespace hb::client
