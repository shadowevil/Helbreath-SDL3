#include "character_select_screen.h"

#include "character_create_screen.h"

#include "asset_ids.h"
#include "lang.h"
#include "login_screen.h"
#include "main_menu_screen.h"
#include "screen_manager.h"
#include "ui_colors.h"

#include "shared/net/ports.h"
#include "shared/net/timing.h"
#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <format>
#include <vector>

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};

// slot geometry from the original (Game.cpp:19963+): four columns, boxes drawn at
// (110 + i*109 - 7, 63 - 9)
constexpr int slot_count = 4;
constexpr int slot_x_first = 103;
constexpr int slot_x_step = 109;
constexpr int slot_y = 54;

// the five side buttons share x 360..545; y bands from the original hover tests
constexpr int button_count = 5;
constexpr int button_left = 360;
constexpr int button_right = 545;
constexpr int button_tops[button_count] = {283, 316, 346, 376, 406};
constexpr int button_bottoms[button_count] = {315, 345, 375, 405, 435};

constexpr int button_start = 0;
constexpr int button_new_character = 1;
constexpr int button_delete_character = 2;
constexpr int button_change_password = 3;
constexpr int button_back = 4;

// the character walks inside the slot's oval window, rotating to show every
// direction. Anchors tuned against our slot art (user-calibrated).
constexpr int slot_character_x_first = 157;
constexpr int slot_character_y = 152;
constexpr int slot_name_x_first = 112;
constexpr int slot_name_y = 178;
constexpr int slot_level_x_first = 138;
constexpr int slot_level_y = 195;
constexpr double slot_turn_seconds = 1.1;
constexpr color slot_ink{51, 0, 51, 255}; // the original's RGB(51,0,51)

// delete query layout (original UpdateScreen_OnQueryDeleteCharacter): the stone
// message panel at (162,125), sprite-font title, name line, question, Yes / No
constexpr int delete_panel_x = 162, delete_panel_y = 125;
constexpr int delete_title_x = 258, delete_title_y = 160;
constexpr int delete_label_x = 215, delete_label_y = 195;
constexpr int delete_name_x = 335, delete_name_y = 195;
constexpr int delete_question_left = 178, delete_question_right = 453, delete_question_y = 220;
constexpr int delete_yes_x = 200, delete_no_x = 370, delete_buttons_y = 244;

// password change layout (original UpdateScreen_OnChangePassword): the large
// dialog at (153,112) with its baked form-text layer and corner accent; the
// account row plus three password inputs; Change / Cancel at y 320
constexpr int password_panel_x = 153, password_panel_y = 112;
constexpr int password_accent_dx = 157, password_accent_dy = 109;
// rows from the original (labels x 206, values x 314, y 155/179/203/227)
constexpr int password_label_x = 206;
constexpr int password_value_x = 314;
constexpr int password_row_ys[4] = {155, 179, 203, 227};
constexpr const char* password_label_ids[4] = {"charselect.password_account",
                                               "charselect.password_old",
                                               "charselect.password_new",
                                               "charselect.password_confirm"};
constexpr rect password_field_rects[3] = {
	{310, 175, 115, 20}, {310, 199, 115, 20}, {310, 223, 115, 20}};
// guidance fills the space between the form and the buttons: a live match line,
// directions, and the warning
constexpr int password_text_center_x = 320;
constexpr int password_match_y = 254;
constexpr int password_hint1_y = 272;
constexpr int password_hint2_y = 287;
constexpr int password_warning_y = 302;
constexpr color password_match_color{20, 90, 20, 255};
constexpr color password_nomatch_color{120, 20, 20, 255};
constexpr int password_change_x = 197, password_cancel_x = 370, password_buttons_y = 320;
constexpr std::size_t password_max = 10;

constexpr int query_button_width = 74, query_button_height = 20;
constexpr double request_timeout_seconds = hb::shared::net::request_timeout_seconds;
constexpr const char* login_server_host = "127.0.0.1";

constexpr color ink{5, 5, 5, 255};
constexpr color value_ink{25, 35, 25, 255};

int button_at(int x, int y)
{
	if (x <= button_left || x >= button_right)
	{
		return -1;
	}
	for (int i = 0; i < button_count; ++i)
	{
		if (y >= button_tops[i] && y <= button_bottoms[i])
		{
			return i;
		}
	}
	return -1;
}

bool inside_button(int x, int y, int button_x, int button_y)
{
	return x >= button_x && x <= button_x + query_button_width && y >= button_y &&
	       y <= button_y + query_button_height;
}

#ifdef DEF_CLAUDE_TESTING
std::vector<std::string> split_csv(const std::string& text)
{
	std::vector<std::string> parts;
	std::string current;
	for (const char character : text)
	{
		if (character == ',')
		{
			parts.push_back(current);
			current.clear();
		}
		else
		{
			current.push_back(character);
		}
	}
	parts.push_back(current);
	return parts;
}
#endif

} // namespace

character_select_screen::character_select_screen(screen_context& context, std::string autotest_spec)
	: screen(context), m_entities(context.target, context.asset_root),
	  m_old_password(password_field_rects[0], context.font_regular, true, password_max),
	  m_new_password(password_field_rects[1], context.font_regular, true, password_max),
	  m_confirm_password(password_field_rects[2], context.font_regular, true, password_max),
	  m_overlay(context.font_regular, context.font_medieval,
	            context.ui_widgets[ui_widgets::overlay_panel]),
	  m_autotest_spec(std::move(autotest_spec))
{
	m_password_boxes.add(m_old_password);
	m_password_boxes.add(m_new_password);
	m_password_boxes.add(m_confirm_password);
	rebuild_slot_dolls();
}

void character_select_screen::rebuild_slot_dolls()
{
	namespace game = hb::shared::game;

	m_slot_dolls.clear();
	m_characters.clear();
	const auto& summaries = m_context.session.characters;
	m_characters.resize(summaries.size());

	for (std::size_t i = 0; i < summaries.size() && i < slot_count; ++i)
	{
		game::player& character = m_characters[i];
		character.look() = summaries[i].look;
		// the original slots show the character walking in place, rotating
		character.start_action(game::entity_action::walk_peace);
		character.set_direction(4);
		m_slot_dolls.emplace_back(character,
		                          slot_character_x_first + static_cast<int>(i) * slot_x_step,
		                          slot_character_y);
	}
}

void character_select_screen::handle_event(const event& incoming)
{
	if (incoming.type == event_type::mouse_move)
	{
		m_mouse_x = incoming.x;
		m_mouse_y = incoming.y;
	}

	if (m_overlay.handle_event(incoming))
	{
		return;
	}

	// modal panels above the page
	if (m_mode == panel_mode::confirm_delete)
	{
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			close_panel();
			return;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			if (inside_button(incoming.x, incoming.y, delete_yes_x, delete_buttons_y))
			{
				send_delete(m_delete_name);
			}
			else if (inside_button(incoming.x, incoming.y, delete_no_x, delete_buttons_y))
			{
				close_panel();
			}
		}
		return;
	}
	if (m_mode == panel_mode::change_password)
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
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			if (inside_button(incoming.x, incoming.y, password_change_x, password_buttons_y))
			{
				submit_password_form();
			}
			else if (inside_button(incoming.x, incoming.y, password_cancel_x, password_buttons_y))
			{
				close_panel();
			}
		}
		return;
	}

	if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
	{
		m_context.manager.set_screen<main_menu_screen>(); // original ESC behavior
		return;
	}

	if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
	{
		// slot click: sticky selection like the original's focus
		const hb::shared::pak::sprite_frame slot_frame =
			m_context.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::slot_box_normal);
		for (int i = 0; i < slot_count; ++i)
		{
			const int left = slot_x_first + i * slot_x_step;
			if (incoming.x >= left && incoming.x < left + slot_frame.width &&
			    incoming.y >= slot_y && incoming.y < slot_y + slot_frame.height)
			{
				m_selected_slot = i;
				return;
			}
		}

		const int button = button_at(incoming.x, incoming.y);
		if (button >= 0)
		{
			activate_button(button);
		}
	}
}

void character_select_screen::activate_button(int button)
{
	switch (button)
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
		// entering the world arrives with the world server slice
		m_overlay.show_message(lang::get("charselect.title"), lang::get("charselect.deferred"));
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
	if (m_awaiting_response)
	{
		return;
	}
	hb::shared::net::tcp_socket socket;
	if (!socket.connect_begin(login_server_host, hb::shared::net::login_server_port))
	{
		finish_request("account.error_connect", false);
		return;
	}
	m_connection.emplace(std::move(socket));

	hb::shared::net::delete_character_request request;
	request.account = m_context.session.account;
	request.password = m_context.session.password;
	request.name = name;
	m_connection->queue_message(request.serialize());
	m_awaiting_response = true;
	m_awaiting_delete = true;
	m_awaiting_elapsed = 0.0;
	m_overlay.show_busy(lang::get("charselect.delete_title"), lang::get("charselect.deleting"));
}

void character_select_screen::submit_password_form()
{
	if (m_new_password.get_value() != m_confirm_password.get_value())
	{
		m_overlay.show_message(lang::get("charselect.password_title"),
		                       lang::get("charselect.password_mismatch"));
		return;
	}
	if (m_new_password.get_value().size() < 4)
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
	if (m_awaiting_response)
	{
		return;
	}
	hb::shared::net::tcp_socket socket;
	if (!socket.connect_begin(login_server_host, hb::shared::net::login_server_port))
	{
		finish_request("account.error_connect", false);
		return;
	}
	m_connection.emplace(std::move(socket));

	hb::shared::net::change_password_request request;
	request.account = m_context.session.account;
	request.old_password = old_password;
	request.new_password = new_password;
	m_connection->queue_message(request.serialize());
	m_awaiting_response = true;
	m_awaiting_delete = false;
	m_awaiting_elapsed = 0.0;
	m_overlay.show_busy(lang::get("charselect.password_title"),
	                    lang::get("charselect.password_changing"));
	// remembered on success so subsequent requests re-authenticate correctly
	m_context.session.password = new_password;
}

void character_select_screen::finish_request(std::string_view lang_id, bool success)
{
	m_awaiting_response = false;
	if (m_connection.has_value())
	{
		m_connection->close();
		m_connection.reset();
	}
#ifdef DEF_CLAUDE_TESTING
	if (!m_autotest_spec.empty())
	{
		log::info("charselect autotest result: {} ({})", lang_id, success ? "success" : "failure");
	}
#endif
	if (success)
	{
		close_panel();
	}
	m_overlay.show_message(lang::get(m_awaiting_delete ? "charselect.delete_title"
	                                                   : "charselect.password_title"),
	                       lang::get(lang_id));
}

void character_select_screen::update(double step_seconds)
{
	m_overlay.update(step_seconds);
	m_password_boxes.update(step_seconds);
	m_turn_elapsed += step_seconds;
	const bool turn_now = m_turn_elapsed >= slot_turn_seconds;
	if (turn_now)
	{
		m_turn_elapsed -= slot_turn_seconds;
	}
	for (doll& slot_doll : m_slot_dolls)
	{
		slot_doll.update(step_seconds);
		if (turn_now)
		{
			slot_doll.subject().turn(1);
		}
	}

#ifdef DEF_CLAUDE_TESTING
	// agent autotest ops (see the class comment)
	if (!m_autotest_spec.empty() && !m_autotest_fired)
	{
		m_autotest_fired = true;
		const auto parts = split_csv(m_autotest_spec);
		const std::string& op = parts[0];
		if (parts.size() >= 3)
		{
			m_context.session.account = parts[1];
			m_context.session.password = parts[2];
		}
		if (op == "passwd" && parts.size() >= 4)
		{
			send_password_change(m_context.session.password, parts[3]);
		}
		else if (op == "delete" && parts.size() >= 4)
		{
			send_delete(parts[3]);
		}
		else if (op == "show-passwd")
		{
			open_password_change();
		}
		else if (op == "show-delete" && parts.size() >= 4)
		{
			m_delete_name = parts[3];
			m_mode = panel_mode::confirm_delete;
		}
	}
#endif

	if (!m_awaiting_response)
	{
		return;
	}
	m_awaiting_elapsed += step_seconds;

	std::vector<hb::shared::net::message> received;
	const bool alive = m_connection.has_value() && m_connection->pump_receive(received);
	for (const auto& incoming : received)
	{
		if (m_awaiting_delete)
		{
			const auto response = hb::shared::net::delete_character_response::deserialize(incoming);
			if (!response.has_value())
			{
				continue;
			}
			using result = hb::shared::net::delete_character_result;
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
			else if (response->result == result::not_found)
			{
				finish_request("charselect.no_character", false);
			}
			else
			{
				finish_request("charselect.delete_failed", false);
			}
			return;
		}
		const auto response = hb::shared::net::change_password_response::deserialize(incoming);
		if (!response.has_value())
		{
			continue;
		}
		using result = hb::shared::net::change_password_result;
		if (response->result == result::ok)
		{
			finish_request("charselect.password_changed", true);
		}
		else if (response->result == result::bad_credentials)
		{
			finish_request("login.failed_credentials", false);
		}
		else if (response->result == result::invalid_input)
		{
			finish_request("charselect.password_invalid", false);
		}
		else
		{
			finish_request("charselect.password_failed", false);
		}
		return;
	}
	if (!alive || (m_connection.has_value() && !m_connection->flush()) ||
	    m_awaiting_elapsed > request_timeout_seconds)
	{
		finish_request("account.error_connect", false);
	}
}

void character_select_screen::render_delete_confirm(renderer& target)
{
	sprite& widgets = m_context.ui_widgets[ui_widgets::overlay_panel];
	widgets.draw(target, 0, delete_panel_x, delete_panel_y);

	m_context.font_medieval.draw_text_embossed(target, lang::get("charselect.delete_title"),
	                                           delete_title_x, delete_title_y,
	                                           ui_colors::sprfont_headline,
	                                           ui_colors::sprfont_headline_emboss);
	font& body = m_context.font_regular;
	body.draw_text(target, lang::get("charselect.delete_name_label"), delete_label_x,
	               delete_label_y, ink);
	body.draw_text(target, m_delete_name, delete_name_x, delete_name_y, value_ink);
	const std::string_view question = lang::get("charselect.delete_question");
	const int question_x = delete_question_left +
	                       (delete_question_right - delete_question_left -
	                        body.measure_text(question)) / 2;
	body.draw_text(target, question, question_x, delete_question_y, ink);

	sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
	const bool over_yes = inside_button(m_mouse_x, m_mouse_y, delete_yes_x, delete_buttons_y);
	const bool over_no = inside_button(m_mouse_x, m_mouse_y, delete_no_x, delete_buttons_y);
	buttons.draw(target, over_yes ? ui_widgets::yes_hover : ui_widgets::yes_idle, delete_yes_x,
	             delete_buttons_y);
	buttons.draw(target, over_no ? ui_widgets::no_hover : ui_widgets::no_idle, delete_no_x,
	             delete_buttons_y);
}

void character_select_screen::render_password_change(renderer& target)
{
	sprite& panel = m_context.ui_widgets[ui_widgets::password_panel];
	panel.draw(target, ui_widgets::password_plate, password_panel_x, password_panel_y);
	panel.draw(target, ui_widgets::password_form_text, password_panel_x, password_panel_y);
	panel.draw(target, ui_widgets::password_accent, password_panel_x + password_accent_dx,
	           password_panel_y + password_accent_dy);

	font& body = m_context.font_regular;
	for (int row = 0; row < 4; ++row)
	{
		body.draw_text(target, lang::get(password_label_ids[row]), password_label_x,
		               password_row_ys[row], value_ink);
	}
	body.draw_text(target, m_context.session.account, password_value_x, password_row_ys[0],
	               value_ink);
	m_password_boxes.render(target);

	// live feedback and directions between the form and the buttons
	const auto draw_centered = [&](std::string_view text, int y, const color& text_color)
	{
		body.draw_text(target, text, password_text_center_x - body.measure_text(text) / 2, y,
		               text_color);
	};
	if (!m_new_password.get_value().empty() || !m_confirm_password.get_value().empty())
	{
		const bool match = m_new_password.get_value() == m_confirm_password.get_value();
		draw_centered(lang::get(match ? "charselect.password_match" : "charselect.password_nomatch"),
		              password_match_y, match ? password_match_color : password_nomatch_color);
	}
	draw_centered(lang::get("charselect.password_hint1"), password_hint1_y, ink);
	draw_centered(lang::get("charselect.password_hint2"), password_hint2_y, ink);
	draw_centered(lang::get("charselect.password_warning"), password_warning_y,
	              password_nomatch_color);

	sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
	const bool over_change =
		inside_button(m_mouse_x, m_mouse_y, password_change_x, password_buttons_y);
	const bool over_cancel =
		inside_button(m_mouse_x, m_mouse_y, password_cancel_x, password_buttons_y);
	buttons.draw(target, over_change ? ui_widgets::change_hover : ui_widgets::change_idle,
	             password_change_x, password_buttons_y);
	buttons.draw(target, over_cancel ? ui_widgets::cancel_hover : ui_widgets::cancel_idle,
	             password_cancel_x, password_buttons_y);
}

void character_select_screen::render(renderer& target)
{
	target.clear(background_color);
	m_context.ui_screens[ui_screens::character_select].draw(target, 0, 0, 0);

	sprite& pieces = m_context.ui_widgets[ui_widgets::buttons];

	// the five button idles are pivot-positioned: draw at the origin
	for (int i = 0; i < button_count; ++i)
	{
		pieces.draw(target, ui_widgets::select_idle_first + static_cast<std::size_t>(i), 0, 0);
	}

	// slot boxes: selected slot gets the lit frame (original frames 61/62)
	const hb::shared::pak::sprite_frame slot_frame = pieces.get_frame(ui_widgets::slot_box_normal);
	font& body = m_context.font_regular;
	for (int i = 0; i < slot_count; ++i)
	{
		const std::size_t frame = (i == m_selected_slot) ? ui_widgets::slot_box_selected
		                                                 : ui_widgets::slot_box_normal;
		const int left = slot_x_first + i * slot_x_step;
		pieces.draw(target, frame, left, slot_y);

		if (static_cast<std::size_t>(i) < m_slot_dolls.size())
		{
			// the character walking in the slot's oval, name and level at the
			// engraved label lines (user-calibrated positions)
			const auto& summary = m_context.session.characters[static_cast<std::size_t>(i)];
			m_slot_dolls[static_cast<std::size_t>(i)].render(target, m_entities);
			body.draw_text(target, summary.name, slot_name_x_first + i * slot_x_step, slot_name_y,
			               slot_ink);
			body.draw_text(target, std::format("{}", summary.level),
			               slot_level_x_first + i * slot_x_step, slot_level_y, slot_ink);
		}
		else
		{
			const std::string_view empty_label = lang::get("charselect.empty");
			const int label_x = left + (slot_frame.width - body.measure_text(empty_label)) / 2;
			const int label_y = slot_y + (slot_frame.height - body.get_line_height()) / 2;
			body.draw_text_shadowed(target, empty_label, label_x, label_y,
			                        ui_colors::charselect_text, ui_colors::text_shadow);
		}
	}

	// hover variant over the idle when the mouse is in a button band
	const int hovered = button_at(m_mouse_x, m_mouse_y);
	if (hovered >= 0 && m_mode == panel_mode::none)
	{
		pieces.draw(target, ui_widgets::select_hover_first + static_cast<std::size_t>(hovered), 0, 0);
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

} // namespace hb::client