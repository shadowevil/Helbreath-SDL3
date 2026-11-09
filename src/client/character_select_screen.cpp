#include "character_select_screen.h"
#include "ui_colors.h"

#include "ui_slots.h"
#include "character_create_screen.h"
#include "content_box.h"
#include "content_cache.h" // content_localization::resolve (localized map name on the card)
#include "entity_renderer.h"
#include "in_game_screen.h"
#include "item_catalog.h" // display_id -> on-character model (dressed slot doll)
#include "lang.h"
#include "login_screen.h"
#include "main_menu_screen.h"
#include "screen_manager.h"
#include "sound_manager.h"
#include "sprite.h"
#include "world_assets.h" // the tile prefetch at the Start click

#include "shared/game/localization.h" // ns_map / field_name (resolve the localized map name on the card)
#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	rect character_select_screen::entry_rect(int slot)
	{
		const int col = slot % grid_cols;
		const int row = slot / grid_cols;
		return rect{grid_interior.x + col * (entry_w + entry_gap), grid_interior.y + row * (entry_h + entry_gap),
		            entry_w, entry_h};
	}

	int character_select_screen::slot_at(int x, int y)
	{
		for (int i = 0; i < slot_count; ++i)
		{
			if (entry_rect(i).contains(x, y))
			{
				return i;
			}
		}
		return no_slot;
	}

	void character_select_screen::layout_buttons()
	{
		const rect nav = kit_button::frame_size(ui_widgets::button_width::xl);
		const int nav_total = button_count * nav.width + (button_count - 1) * nav_button_gap;
		const int nav_first_x = (native_width - nav_total) / 2;
		for (int i = 0; i < button_count; ++i)
		{
			m_nav_buttons[static_cast<std::size_t>(i)].place(nav_first_x + i * (nav.width + nav_button_gap),
			                                                 nav_button_y);
		}
		// each dialog's answer pair, centred, its bottom a fixed margin off the panel's
		const int answer_h = m_delete_yes.frame_size().height;
		kit_button::place_centred_pair(m_delete_yes, m_delete_no, delete_area,
		                               delete_area.y + delete_area.height - dialog_button_bottom_margin - answer_h,
		                               dialog_button_gap);
		kit_button::place_centred_pair(m_password_change, m_password_cancel, password_area,
		                               password_area.y + password_area.height - dialog_button_bottom_margin - answer_h,
		                               dialog_button_gap);
	}

	void character_select_screen::cancel_controls_press()
	{
		for (kit_button& button : m_nav_buttons)
		{
			button.cancel_press();
		}
		m_delete_yes.cancel_press();
		m_delete_no.cancel_press();
		m_password_change.cancel_press();
		m_password_cancel.cancel_press();
	}

	bool character_select_screen::has_selected_character() const
	{
		return m_selected_slot >= 0 && static_cast<std::size_t>(m_selected_slot) < m_context.session.characters.size();
	}

	bool character_select_screen::nav_button_enabled(int button) const
	{
		const auto which = static_cast<nav_button>(button);
		if (which == button_start || which == button_delete_character)
		{
			return has_selected_character();
		}
		return true;
	}

	character_select_screen::character_select_screen(screen_context& context)
		: screen(context),
		  m_old_password(password_field_rects[0], context.font_general, true, password_max),
		  m_new_password(password_field_rects[1], context.font_general, true, password_max),
		  m_confirm_password(password_field_rects[2], context.font_general, true, password_max),
		  m_overlay(context)
	{
		m_password_boxes.add(m_old_password);
		m_password_boxes.add(m_new_password);
		m_password_boxes.add(m_confirm_password);
		layout_buttons();
		rebuild_slot_dolls();
	}

	void character_select_screen::rebuild_slot_dolls()
	{
		namespace game = hb::shared::game;

		m_slot_dolls.clear();
		m_slot_levels.clear();
		m_characters.clear();
		const auto& summaries = m_context.session.characters;
		m_characters.resize(summaries.size());

		for (std::size_t i = 0; i < summaries.size() && i < slot_count; ++i)
		{
			game::player& character = m_characters[i];
			character.look() = summaries[i].look;
			// stand still, facing the camera; no walking, no rotation
			character.start_action(game::entity_action::stand_peace);
			character.set_direction(facing_south);
			const rect entry = entry_rect(static_cast<int>(i));
			m_slot_dolls.emplace_back(character, entry.x + entry_doll_dx, entry.y + entry_doll_dy);
			const int level = summaries[i].level;
			// already abbreviated ("Lv. N"); drawn in the smaller subtext font under the name
			m_slot_levels.push_back(lang::format("charselect.level", {std::to_string(level)}));
		}
	}

	void character_select_screen::handle_event(const event& incoming)
	{
		if (m_overlay.is_active())
		{
			cancel_controls_press();
			m_overlay.handle_event(incoming);
			return;
		}

		// the modal dialogs above the page take everything while they are open
		if (m_mode == panel_mode::confirm_delete)
		{
			handle_delete_confirm_event(incoming);
			return;
		}
		if (m_mode == panel_mode::change_password)
		{
			handle_password_change_event(incoming);
			return;
		}

		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			m_context.manager.set_screen<main_menu_screen>();
			return;
		}

		if (incoming.type == event_type::key_down)
		{
			handle_grid_key(incoming.key);
			return;
		}

		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			handle_page_click(incoming.x, incoming.y);
		}
		// the action row fires on a release inside its own press; a disabled button still takes its press
		for (std::size_t i = 0; i < m_nav_buttons.size(); ++i)
		{
			kit_button& button = m_nav_buttons[i];
			button.set_enabled(nav_button_enabled(static_cast<int>(i)));
			bool activated = false;
			button.handle_event(incoming, m_context.audio, activated);
			if (activated)
			{
				activate_button(static_cast<int>(i)); // may replace this screen: nothing below may touch it
				return;
			}
		}
	}

	void character_select_screen::handle_delete_confirm_event(const event& incoming)
	{
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			close_panel();
			return;
		}
		bool activated = false;
		m_delete_yes.handle_event(incoming, m_context.audio, activated);
		if (activated)
		{
			send_delete(m_delete_name);
			return;
		}
		m_delete_no.handle_event(incoming, m_context.audio, activated);
		if (activated)
		{
			close_panel();
		}
	}

	void character_select_screen::handle_password_change_event(const event& incoming)
	{
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			close_panel();
			return;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::enter)
		{
			submit_password_form();
			return;
		}
		if (m_password_boxes.handle_event(incoming))
		{
			return;
		}
		bool activated = false;
		m_password_change.handle_event(incoming, m_context.audio, activated);
		if (activated)
		{
			submit_password_form();
			return;
		}
		m_password_cancel.handle_event(incoming, m_context.audio, activated);
		if (activated)
		{
			close_panel();
		}
	}

	void character_select_screen::handle_grid_key(key_code key)
	{
		// the arrows walk the 3x2 grid, landing only on a filled card; Enter enters the game
		if (key == key_code::enter)
		{
			send_enter_game();
			return;
		}
		int col = m_selected_slot % grid_cols;
		int row = m_selected_slot / grid_cols;
		switch (key)
		{
		case key_code::left:
			col = std::max(0, col - 1);
			break;
		case key_code::right:
			col = std::min(grid_cols - 1, col + 1);
			break;
		case key_code::up:
			row = std::max(0, row - 1);
			break;
		case key_code::down:
			row = std::min(grid_rows - 1, row + 1);
			break;
		default:
			return;
		}
		const int landing = row * grid_cols + col;
		if (landing < static_cast<int>(m_slot_dolls.size()))
		{
			m_selected_slot = landing;
		}
	}

	void character_select_screen::handle_page_click(int x, int y)
	{
		// a press selects a card (a pick, so on the press) and a double-click enters with it
		const int slot = slot_at(x, y);
		if (slot >= 0 && static_cast<std::size_t>(slot) < m_slot_dolls.size())
		{
			const bool double_click =
				slot == m_last_click_slot && (m_anim_elapsed - m_last_click_at) <= double_click_seconds;
			m_selected_slot = slot;
			m_last_click_slot = slot;
			m_last_click_at = m_anim_elapsed;
			if (double_click)
			{
				send_enter_game();
			}
		}
	}

	void character_select_screen::activate_button(int button)
	{
		switch (static_cast<nav_button>(button))
		{
		case button_new_character:
			m_context.manager.set_screen<character_create_screen>();
			break;
		case button_delete_character:
			open_delete_confirm();
			break;
		case button_change_password:
			open_password_change();
			break;
		case button_start:
			send_enter_game();
			break;
		case button_back:
			m_context.manager.set_screen<main_menu_screen>(); // original: back to the menu
			break;
		default:
			break;
		}
	}

	void character_select_screen::open_delete_confirm()
	{
		cancel_controls_press();
		const auto& characters = m_context.session.characters;
		if (static_cast<std::size_t>(m_selected_slot) >= characters.size())
		{
			m_overlay.show_message(lang::get("charselect.title"), lang::get("charselect.no_character"));
			return;
		}
		m_delete_name = characters[static_cast<std::size_t>(m_selected_slot)].name;
		m_mode = panel_mode::confirm_delete;
	}

	void character_select_screen::open_password_change()
	{
		cancel_controls_press();
		m_old_password.clear();
		m_new_password.clear();
		m_confirm_password.clear();
		m_password_boxes.activate(0);
		m_mode = panel_mode::change_password;
	}

	void character_select_screen::close_panel()
	{
		m_mode = panel_mode::none;
		m_old_password.set_active(false);
		m_new_password.set_active(false);
		m_confirm_password.set_active(false);
	}

	void character_select_screen::send_delete(const std::string& name)
	{
		if (m_request.active())
		{
			return;
		}
		hb::shared::net::delete_character_request request;
		request.account = m_context.session.account;
		request.password = m_context.session.password;
		request.name = name;
		m_pending = pending_request::delete_character;
		const auto sign = [request](std::int32_t window_offset) mutable
		{
			request.build = hb::shared::net::make_build_token(hb::shared::net::delete_character_request::id, window_offset);
			return request.serialize();
		};
		if (!m_request.begin_signed(sign, m_context.session))
		{
			finish_request("account.error_connect", false);
			return;
		}
		m_overlay.show_busy(lang::get("charselect.delete_title"), lang::get("charselect.deleting"),
		                    [this]() { cancel_request(); });
	}

	void character_select_screen::submit_password_form()
	{
		if (m_new_password.get_value() != m_confirm_password.get_value())
		{
			m_overlay.show_message(lang::get("charselect.password_title"),
			                       lang::get("charselect.password_mismatch"));
			return;
		}
		if (m_new_password.get_value().size() < hb::shared::net::account_password_min_size)
		{
			m_overlay.show_message(lang::get("charselect.password_title"),
			                       lang::get("charselect.password_invalid"));
			return;
		}
		send_password_change(m_old_password.get_value(), m_new_password.get_value());
	}

	void character_select_screen::send_password_change(const std::string& old_password,
	                                                   const std::string& new_password)
	{
		if (m_request.active())
		{
			return;
		}
		hb::shared::net::change_password_request request;
		request.account = m_context.session.account;
		request.old_password = old_password;
		request.new_password = new_password;
		m_pending = pending_request::change_password;
		const auto sign = [request](std::int32_t window_offset) mutable
		{
			request.build = hb::shared::net::make_build_token(hb::shared::net::change_password_request::id, window_offset);
			return request.serialize();
		};
		if (!m_request.begin_signed(sign, m_context.session))
		{
			finish_request("account.error_connect", false);
			return;
		}
		m_overlay.show_busy(lang::get("charselect.password_title"), lang::get("charselect.password_changing"),
		                    [this]() { cancel_request(); });
		// adopted only on success (on_password_response), so a refused or cancelled change keeps the old one
		m_pending_password = new_password;
	}

	void character_select_screen::send_enter_game(bool force_logout)
	{
		if (m_request.active())
		{
			return;
		}
		m_force_logout_next = force_logout;
		const auto& characters = m_context.session.characters;
		if (static_cast<std::size_t>(m_selected_slot) >= characters.size())
		{
			m_overlay.show_message(lang::get("charselect.title"), lang::get("charselect.no_character"));
			return;
		}
		// HB-0886: a fresh login first (same credentials, cached profile) mints the ledger row the entry spends
		m_pending = pending_request::entry_login;
		if (!m_request.begin_signed(login_screen::login_builder(m_context.session.account, m_context.session.password),
		                            m_context.session))
		{
			finish_request("account.error_connect", false);
			return;
		}
		m_overlay.show_busy(lang::get("entergame.title"), lang::get("world.entering"), [this]() { cancel_request(); });
		// the saved map's tile sheets start decoding now, under the login round trip
		const std::string& map_name = characters[static_cast<std::size_t>(m_selected_slot)].map_name;
		if (!map_name.empty())
		{
			// a layout-instance map has no file of its own: a miss only loses the head start
			if (const std::optional<std::filesystem::path> map_path = m_context.world.map_path(map_name, false))
			{
				m_context.world.tiles.prefetch_map(*map_path);
			}
		}
	}

	bool character_select_screen::on_entry_login_response(const hb::shared::net::message& incoming)
	{
		const auto response = hb::shared::net::login_response::deserialize(incoming);
		if (!response.has_value())
		{
			return false;
		}
		if (response->result == hb::shared::net::login_result::clock_skew && resend_after_skew(response->server_window))
		{
			return true; // resent once with the server's window
		}
		m_request.finish();
		if (response->result != hb::shared::net::login_result::ok)
		{
			m_pending = pending_request::none;
			m_overlay.show_message(lang::get("entergame.title"), login_screen::refusal_text(*response));
			return true;
		}
		m_context.session.ledger_id = response->ledger_id;
		send_entry_request(); // the busy overlay stays up: one more round trip
		return true;
	}

	void character_select_screen::send_entry_request()
	{
		const auto& characters = m_context.session.characters;
		if (static_cast<std::size_t>(m_selected_slot) >= characters.size())
		{
			m_pending = pending_request::none;
			m_overlay.show_message(lang::get("charselect.title"), lang::get("charselect.no_character"));
			return;
		}
		hb::shared::net::enter_game_request request;
		request.account = m_context.session.account;
		request.password = m_context.session.password;
		request.character = characters[static_cast<std::size_t>(m_selected_slot)].name;
		request.ledger_id = m_context.session.ledger_id; // HB-0886: the row the fresh login just minted
		request.force_logout = m_force_logout_next;
		m_force_logout_next = false; // one forced attempt per click: any later entry is a plain one
		m_pending = pending_request::enter_game;
		const auto sign = [request](std::int32_t window_offset) mutable
		{
			request.build = hb::shared::net::make_build_token(hb::shared::net::enter_game_request::id, window_offset);
			return request.serialize();
		};
		if (!m_request.begin_signed(sign, m_context.session))
		{
			finish_request("account.error_connect", false);
		}
	}

	std::string_view character_select_screen::pending_title_id() const
	{
		switch (m_pending)
		{
		case pending_request::delete_character:
			return "charselect.delete_title";
		case pending_request::change_password:
			return "charselect.password_title";
		case pending_request::entry_login:
		case pending_request::enter_game:
			return "entergame.title";
		case pending_request::none:
		default:
			return "charselect.title";
		}
	}

	void character_select_screen::cancel_request()
	{
		// the player gave up the wait (the overlay hid itself first): drop the request so a late answer has no
		// connection to arrive on, and return to the idle page
		m_request.finish();
		m_pending = pending_request::none;
		m_pending_password.clear();
		close_panel();
	}

	void character_select_screen::finish_request(std::string_view lang_id, bool success)
	{
		m_request.finish();
		if (success)
		{
			close_panel();
		}
		m_overlay.show_message(lang::get(pending_title_id()), lang::get(lang_id));
	}

	void character_select_screen::update(double step_seconds)
	{
		m_overlay.update(step_seconds);
		m_password_boxes.update(step_seconds);
		m_anim_elapsed += step_seconds;
		for (doll& slot_doll : m_slot_dolls)
		{
			slot_doll.subject().advance(step_seconds); // advance the standing idle animation (no turning)
		}

		std::vector<hb::shared::net::message> received;
		const server_request::status state = m_request.update(step_seconds, received);
		for (const auto& incoming : received)
		{
			bool answered = false;
			switch (m_pending)
			{
			case pending_request::delete_character:
				answered = on_delete_response(incoming);
				break;
			case pending_request::change_password:
				answered = on_password_response(incoming);
				break;
			case pending_request::entry_login:
				answered = on_entry_login_response(incoming);
				break;
			case pending_request::enter_game:
				answered = on_enter_game_response(incoming);
				break;
			case pending_request::none:
			default:
				break;
			}
			if (answered)
			{
				return;
			}
		}
		if (state == server_request::status::failed)
		{
			finish_request("account.error_connect", false);
		}
	}

	bool character_select_screen::resend_after_skew(std::uint32_t server_window)
	{
		const auto retry = m_request.retry_after_skew(server_window);
		if (retry == server_request::skew_retry::connect_failed)
		{
			finish_request("account.error_connect", false);
		}
		return retry != server_request::skew_retry::skew_again;
	}

	bool character_select_screen::on_delete_response(const hb::shared::net::message& incoming)
	{
		const auto response = hb::shared::net::delete_character_response::deserialize(incoming);
		if (!response.has_value())
		{
			return false;
		}
		using result = hb::shared::net::delete_character_result;
		if (response->result == result::clock_skew && resend_after_skew(response->server_window))
		{
			return true; // resent once with the server's window
		}
		if (response->result == result::ok)
		{
			m_context.session.characters = response->characters;
			rebuild_slot_dolls();
			finish_request("charselect.deleted", true);
		}
		else if (response->result == result::bad_credentials)
		{
			finish_request("login.failed_credentials", false);
		}
		else if (response->result == result::build_mismatch || response->result == result::clock_skew)
		{
			finish_request("login.error_build_mismatch", false);
		}
		else if (response->result == result::not_found)
		{
			finish_request("charselect.no_character", false);
		}
		else
		{
			finish_request("charselect.delete_failed", false);
		}
		return true;
	}

	bool character_select_screen::on_password_response(const hb::shared::net::message& incoming)
	{
		const auto response = hb::shared::net::change_password_response::deserialize(incoming);
		if (!response.has_value())
		{
			return false;
		}
		using result = hb::shared::net::change_password_result;
		if (response->result == result::clock_skew && resend_after_skew(response->server_window))
		{
			return true; // resent once with the server's window
		}
		if (response->result == result::ok)
		{
			// remembered so subsequent requests re-authenticate correctly
			m_context.session.password = std::move(m_pending_password);
			m_pending_password.clear();
			finish_request("charselect.password_changed", true);
		}
		else if (response->result == result::bad_credentials)
		{
			finish_request("login.failed_credentials", false);
		}
		else if (response->result == result::build_mismatch || response->result == result::clock_skew)
		{
			finish_request("login.error_build_mismatch", false);
		}
		else if (response->result == result::invalid_input)
		{
			finish_request("charselect.password_invalid", false);
		}
		else
		{
			finish_request("charselect.password_failed", false);
		}
		return true;
	}

	bool character_select_screen::on_enter_game_response(const hb::shared::net::message& incoming)
	{
		const auto response = hb::shared::net::enter_game_response::deserialize(incoming);
		if (!response.has_value())
		{
			return false;
		}
		if (response->result == hb::shared::net::enter_game_result::clock_skew &&
		    resend_after_skew(response->server_window))
		{
			return true; // resent once with the server's window
		}
		if (response->result == hb::shared::net::enter_game_result::ok)
		{
			m_request.finish();
			m_overlay.hide();
			const std::string character =
				m_context.session.characters[static_cast<std::size_t>(m_selected_slot)].name;
			m_context.manager.set_screen<in_game_screen>(response->world_host, response->world_port,
			                                             response->ticket, character);
			return true;
		}
		if (response->result == hb::shared::net::enter_game_result::account_suspended)
		{
			m_request.finish();
			m_overlay.show_message(lang::get(pending_title_id()), login_screen::suspended_text(response->suspended_until));
			return true;
		}
		if (response->result == hb::shared::net::enter_game_result::already_in_game)
		{
			m_request.finish();
			m_pending = pending_request::none;
			offer_force_logout(response->in_use_character);
			return true;
		}
		finish_request(enter_game_failure_id(response->result), false);
		return true;
	}

	void character_select_screen::offer_force_logout(const std::string& in_use_character)
	{
		// the name is player data: it goes in as a template argument, raw and never parsed
		const std::array<std::string, 1> name_argument{in_use_character};
		m_overlay.show_choice(lang::get("entergame.title"), lang::get("entergame.already_in_game"), name_argument,
		                      lang::get("entergame.force_logout"), lang::get("entergame.force_cancel"),
		                      [this]() { send_enter_game(true); }, []() {});
	}

	std::string_view character_select_screen::enter_game_failure_id(hb::shared::net::enter_game_result result)
	{
		using enter_result = hb::shared::net::enter_game_result;
		switch (result)
		{
		case enter_result::bad_credentials:
			// HB-0886: the entry login accepted these credentials one round trip ago, so this refusal means a
			// newer login of the account replaced the ledger row (the server sends bad_credentials for that)
			return "entergame.failed_signed_in_elsewhere";
		case enter_result::not_owner:
			return "entergame.failed_not_owner";
		case enter_result::position_invalid:
			return "entergame.failed_position";
		case enter_result::world_full:
			return "entergame.failed_world_full";
		case enter_result::build_mismatch:
		case enter_result::clock_skew:
			return "login.error_build_mismatch";
		case enter_result::world_unavailable:
			return "entergame.failed_unavailable";
		case enter_result::account_banned:
			return "login.error_banned";
		case enter_result::ok:
		case enter_result::already_in_game: // answered by the Force logout popup (on_enter_game_response), never text
		case enter_result::server_error:
		default:
			return "entergame.failed_unknown";
		}
	}

	void character_select_screen::render_delete_confirm(renderer& target)
	{
		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		const rect area = delete_area;
		// the plate stretches to the title it carries (content_box.h), so a long one is never clipped
		const title_plate plate =
			content_box_title_plate(box, m_context.font_title, lang::get("charselect.delete_title"), area.width);
		draw_content_box(target, box, area,
		                 content_box_style{.thick_frame = true, .header = 2, .show_label = true,
		                                   .label_min_width = plate.plate_w, .label_extra_height = plate.extra_h,
		                                   .bottom_ornament = false});

		font& body = m_context.font_general;
		draw_content_box_title(target, box, area, m_context.font_title, plate);

		// the name line and the question, vertically centred between the header plate and the buttons
		const std::string_view name_label = lang::get("charselect.delete_name_label");
		const std::string_view question = lang::get("charselect.delete_question");
		const int line_h = body.get_line_height() + delete_row_leading;
		const int content_top = area.y + dialog_content_top;
		const int row1_y = content_top
		                   + (m_delete_yes.bounds().y - delete_buttons_clearance - content_top
		                      - (2 * line_h - delete_row_leading))
		                         / 2;
		const int row2_y = row1_y + line_h;
		// label then the name in the value colour, as ONE line: the name is an argument (data, never parsed)
		const std::string name_line = rich_text::escape(name_label) + std::string(delete_name_markup);
		const std::array<std::string, 1> name_argument{m_delete_name};
		rich_text::draw_centred(target, m_delete_text[0], name_line, name_argument, rich_text::all_syntax, body, 0,
		                        area.x, area.width, row1_y, ui_colors::panel_hint);
		rich_text::draw_centred(target, m_delete_text[1], question, {}, rich_text::all_syntax, body, 0, area.x,
		                        area.width, row2_y, ui_colors::panel_hint);

		// Yes is the action the query asks for (bold); No backs out
		sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
		m_delete_yes.render(target, buttons, m_context.general_button_faces(), lang::get("charselect.button_yes"));
		m_delete_no.render(target, buttons, m_context.general_button_faces(), lang::get("charselect.button_no"));
	}

	void character_select_screen::render_password_change(renderer& target)
	{
		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		const rect area = password_area;
		// the plate stretches to the title it carries (content_box.h), so a long one is never clipped
		const title_plate plate =
			content_box_title_plate(box, m_context.font_title, lang::get("charselect.password_title"), area.width);
		draw_content_box(target, box, area,
		                 content_box_style{.thick_frame = true, .header = 2, .show_label = true,
		                                   .label_min_width = plate.plate_w, .label_extra_height = plate.extra_h,
		                                   .bottom_ornament = false});

		font& body = m_context.font_general;
		draw_content_box_title(target, box, area, m_context.font_title, plate);

		// the account row, then one label per password field, each beside its box
		constexpr field_label_style front_end_label{.shadowed = true};
		draw_field_label(target, body, lang::get(password_label_ids[0]), password_account_rect, password_label_x,
		                 front_end_label);
		body.draw_text_shadowed(target, m_context.session.account, password_value_x,
		                        password_account_rect.y + (password_account_rect.height - body.get_line_height()) / 2,
		                        ui_colors::panel_body, ui_colors::text_shadow);
		for (std::size_t row = 1; row < password_row_count; ++row)
		{
			draw_field_label(target, body, lang::get(password_label_ids[row]), password_field_rects[row - 1],
			                 password_label_x, front_end_label);
		}
		m_password_boxes.render(target);

		// live feedback and directions between the form and the buttons
		// each line a lang.json template, centred on the form's axis and laid out once (HB-0481)
		const auto draw_centered = [&](rich_text::paragraph& cache, std::string_view text, int y, const color& ink)
		{
			rich_text::draw_centred(target, cache, text, {}, rich_text::all_syntax, body, 0,
			                        password_text_center_x - area.width / 2, area.width, y, ink);
		};
		if (!m_new_password.get_value().empty() || !m_confirm_password.get_value().empty())
		{
			const bool match = m_new_password.get_value() == m_confirm_password.get_value();
			draw_centered(m_password_text[0],
			              lang::get(match ? "charselect.password_match" : "charselect.password_nomatch"),
			              password_match_y, match ? ui_colors::dialog_good : ui_colors::dialog_bad);
		}
		draw_centered(m_password_text[1], lang::get("charselect.password_hint1"), password_hint1_y, ui_colors::panel_hint);
		draw_centered(m_password_text[2], lang::get("charselect.password_hint2"), password_hint2_y, ui_colors::panel_hint);
		draw_centered(m_password_text[3], lang::get("charselect.password_warning"), password_warning_y, ui_colors::dialog_bad);

		// Change is the action the form asks for (bold); Cancel backs out
		sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
		m_password_change.render(target, buttons, m_context.general_button_faces(),
		                         lang::get("charselect.button_change"));
		m_password_cancel.render(target, buttons, m_context.general_button_faces(), lang::get("account.button_cancel"));
	}

	void character_select_screen::render_character_cards(renderer& target)
	{
		// each card: the standing doll DRESSED in its worn gear, the big white name, then the smaller gray
		// level and map lines under it (empty slots blank)
		font& name_font = m_context.font_general_bold;
		font& sub_font = m_context.font_general_label;
		const auto& characters = m_context.session.characters;
		for (int i = 0; i < slot_count; ++i)
		{
			const std::size_t idx = static_cast<std::size_t>(i);
			if (idx >= m_slot_dolls.size())
			{
				continue;
			}
			const rect entry = entry_rect(i);
			// each worn piece resolves to its on-character model and layers as in-world: facing south the cape
			// goes BEHIND the body (the under pass), everything else over it
			auto& character = m_characters[idx];
			const int doll_x = entry.x + entry_doll_dx;
			const int doll_y = entry.y + entry_doll_dy;
			std::vector<equipped_visual> worn;
			for (const auto& piece : characters[idx].worn)
			{
				const item_catalog::item_display* display = item_catalog::get(piece.display_id);
				if (display != nullptr && !display->model.empty())
				{
					worn.push_back(
						equipped_visual{display->model, piece.equip_position, piece.display_id,
						                appearance::item_color{piece.color_id, hb::shared::game::appearance_usage::item}});
				}
			}
			const auto action = static_cast<std::uint8_t>(character.action());
			const std::size_t frame = character.animation_frame();
			const std::uint8_t facing = character.facing();
			m_context.entities.draw_equipment_under_body(character.look(), worn, action, frame, doll_x, doll_y,
			                                             facing, doll_opaque_alpha);
			m_slot_dolls[idx].render(m_context.entities);
			m_context.entities.draw_equipment(character.look(), worn, action, frame, doll_x, doll_y, facing,
			                                  doll_opaque_alpha);

			const int text_x = entry.x + entry_text_dx;
			const int name_y = entry.y + entry_name_dy;
			name_font.draw_text_shadowed(target, characters[idx].name, text_x, name_y, ui_colors::charselect_name,
			                             ui_colors::text_shadow);
			const int level_y = name_y + name_font.get_line_height() + level_line_gap;
			sub_font.draw_text_shadowed(target, m_slot_levels[idx], text_x, level_y, ui_colors::charselect_subtext,
			                            ui_colors::text_shadow);
			if (!characters[idx].map_name.empty())
			{
				const int map_y = level_y + sub_font.get_line_height();
				// the raw internal map id resolved through the content cache (loc_map, delivered at login),
				// falling back to the raw id until it is cached, like in-world's map label
				const std::string map_label = m_context.content.localization().resolve(
					hb::shared::game::localization::ns_map, characters[idx].map_name,
					hb::shared::game::localization::field_name, characters[idx].map_name);
				sub_font.draw_text_shadowed(target, map_label, text_x, map_y, ui_colors::charselect_subtext, ui_colors::text_shadow);
			}
		}
	}

	void character_select_screen::render(renderer& target)
	{
		target.clear(ui_colors::screen_backdrop);
		m_context.ui_screens[ui_screens::character_select].draw_screen_cover(target, 0);

		sprite& box = m_context.ui_widgets[ui_widgets::content_box];

		// the grid panel's fill is translucent so the ornate backdrop shows through
		draw_content_box(target, box, grid_panel,
		                 content_box_style{.thick_frame = true, .header = 0, .bottom_ornament = false,
		                                   .fill_opacity = grid_fill_opacity, .fill_darken = panel_fill_darken});

		// the title on a standalone label plate riding fully above the panel's top edge
		draw_standalone_title_plate(target, box, m_context.font_title, lang::get("charselect.title"),
		                            grid_panel.x + grid_panel.width / 2, grid_panel.y, title_gap);

		// a faint hint of the selection glow on a hovered (non-selected, filled) card, under the doll and text
		const int hover_slot = slot_at(m_context.mouse_x, m_context.mouse_y);
		if (m_mode == panel_mode::none && hover_slot >= 0 && hover_slot != m_selected_slot &&
		    static_cast<std::size_t>(hover_slot) < m_slot_dolls.size())
		{
			draw_inner_glow(target, entry_rect(hover_slot), ui_corner_radius_tooltip, glow_reach,
			                ui_colors::at_alpha(ui_colors::select_card_glow, hover_glow_alpha));
		}

		// the selected card's pulsing glow, under the doll and text
		if (static_cast<std::size_t>(m_selected_slot) < m_slot_dolls.size())
		{
			const double pulse = glow_pulse_base + glow_pulse_depth * std::sin(m_anim_elapsed * glow_pulse_speed);
			const auto alpha = static_cast<std::uint8_t>(std::clamp(pulse, 0.0, 1.0) * full_alpha + round_to_nearest);
			draw_inner_glow(target, entry_rect(m_selected_slot), ui_corner_radius_tooltip, glow_reach,
			                ui_colors::at_alpha(ui_colors::select_card_glow, alpha));
		}

		render_character_cards(target);

		// the account status panel, empty until the server sends notices
		draw_content_box(target, box, status_panel,
		                 content_box_style{.thick_frame = true, .header = 0, .bottom_ornament = false,
		                                   .fill_opacity = grid_fill_opacity, .fill_darken = panel_fill_darken});

		sprite& nav = m_context.ui_widgets[ui_widgets::buttons];
		for (std::size_t i = 0; i < m_nav_buttons.size(); ++i)
		{
			m_nav_buttons[i].set_enabled(nav_button_enabled(static_cast<int>(i)));
			m_nav_buttons[i].render(target, nav, m_context.font_general_label, lang::get(nav_button_ids[i]));
		}

		if (m_mode != panel_mode::none)
		{
			// dim the WHOLE window (not just the 4:3 view) to give focus to the modal dialog
			target.fill_output(ui_colors::modal_veil);
		}
		if (m_mode == panel_mode::confirm_delete)
		{
			render_delete_confirm(target);
		}
		else if (m_mode == panel_mode::change_password)
		{
			render_password_change(target);
		}

		m_overlay.render(target);
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<agent_widget> character_select_screen::agent_widgets()
	{
		std::vector<agent_widget> out;
		const bool live = !m_overlay.is_active();

		// an open dialog takes every event, so it is reported first and the page behind it as disabled
		if (m_mode == panel_mode::confirm_delete)
		{
			add_widget(out, "char_select.delete_yes", widget_kind::button, lang::get("charselect.button_yes"),
			           m_delete_yes.bounds(), live);
			add_widget(out, "char_select.delete_no", widget_kind::button, lang::get("charselect.button_no"),
			           m_delete_no.bounds(), live);
		}
		else if (m_mode == panel_mode::change_password)
		{
			const std::array<const text_box*, 3> fields{&m_old_password, &m_new_password, &m_confirm_password};
			const std::array<std::string_view, 3> field_ids{"char_select.password_old", "char_select.password_new",
			                                                "char_select.password_confirm"};
			for (std::size_t i = 0; i < fields.size(); ++i)
			{
				// the labels sit one row ABOVE the fields (row 0 is the account line), matching the draw
				add_widget_value(out, std::string(field_ids[i]), widget_kind::text_field,
				                 lang::get(password_label_ids[i + 1]), fields[i]->bounds(),
				                 field_value(fields[i]->get_value(), fields[i]->is_masked()), live);
			}
			add_widget(out, "char_select.password_change", widget_kind::button,
			           lang::get("charselect.button_change"),
			           m_password_change.bounds(), live);
			add_widget(out, "char_select.password_cancel", widget_kind::button, lang::get("account.button_cancel"),
			           m_password_cancel.bounds(), live);
		}

		// an empty card is drawn but inert, so it is reported disabled rather than omitted; the label is the
		// character's own server-authored name, shown raw on purpose
		const bool page_live = live && m_mode == panel_mode::none;
		const std::size_t filled = m_slot_dolls.size();
		for (int slot = 0; slot < slot_count; ++slot)
		{
			const bool has_character = static_cast<std::size_t>(slot) < filled;
			const std::string_view name =
				has_character ? std::string_view(m_context.session.characters[static_cast<std::size_t>(slot)].name)
				              : std::string_view{};
			add_widget_value(out, "char_select.slot" + std::to_string(slot), widget_kind::slot, name,
			                 entry_rect(slot), std::string(checkbox_value(slot == m_selected_slot)),
			                 page_live && has_character);
		}
		const std::array<std::string_view, button_count> nav_ids{"char_select.start", "char_select.new",
		                                                         "char_select.delete", "char_select.change_password",
		                                                         "char_select.log_out"};
		for (int i = 0; i < button_count; ++i)
		{
			add_widget(out, std::string(nav_ids[i]), widget_kind::button, lang::get(nav_button_ids[i]),
			           m_nav_buttons[static_cast<std::size_t>(i)].bounds(), page_live && nav_button_enabled(i));
		}
		set_widget_owner(out, 0, "screen:character_select");
		m_overlay.agent_widgets(out);
		return out;
	}
#endif

} // namespace hb::client
