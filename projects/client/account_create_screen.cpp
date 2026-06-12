#include "account_create_screen.h"

#include "asset_ids.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "panel.h"
#include "screen_manager.h"
#include "ui_colors.h"

#include "shared/net/ports.h"
#include "shared/net/timing.h"
#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <utility>
#include <vector>

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};
constexpr color label_color = ui_colors::gold_label;
constexpr color label_shadow_color = ui_colors::text_shadow;
constexpr color title_color = ui_colors::gold_title;
constexpr color title_shadow_color = ui_colors::text_shadow;

// layout: the panel sits right of center so the background art stays visible
constexpr rect panel_area{310, 84, 300, 330};
constexpr int title_y = 100;

constexpr int field_x = 340;
constexpr int field_width = 240;
constexpr int field_height = 20;
constexpr int label_to_box = 16;
constexpr int field_ys[4] = {146, 194, 242, 290}; // box tops; labels sit above

// the three original dialog buttons (74x20), centered row inside the panel
constexpr int button_width = 74;
constexpr int button_height = 20;
constexpr int button_y = 368;
constexpr int button_xs[3] = {340, 423, 506}; // create, clear, cancel

// field caps come from the wire format - the textboxes physically cannot overfill it
constexpr std::size_t username_max = hb::shared::net::account_name_size;
constexpr std::size_t password_max = hb::shared::net::account_password_size;
constexpr std::size_t email_max = hb::shared::net::account_email_size;

// the login server lives on loopback during development; the client config file
// arrives with the cache/login slice
constexpr const char* login_server_host = "127.0.0.1";
constexpr double response_timeout_seconds = hb::shared::net::request_timeout_seconds;

int button_at(int x, int y)
{
	if (y < button_y || y > button_y + button_height)
	{
		return -1;
	}
	for (int i = 0; i < 3; ++i)
	{
		if (x >= button_xs[i] && x <= button_xs[i] + button_width)
		{
			return i;
		}
	}
	return -1;
}

} // namespace

account_create_screen::account_create_screen(screen_context& context, std::string autotest_spec)
	: screen(context),
	  m_username(rect{field_x, field_ys[0], field_width, field_height}, context.font_regular, false, username_max),
	  m_password(rect{field_x, field_ys[1], field_width, field_height}, context.font_regular, true, password_max),
	  m_confirm(rect{field_x, field_ys[2], field_width, field_height}, context.font_regular, true, password_max),
	  m_email(rect{field_x, field_ys[3], field_width, field_height}, context.font_regular, false, email_max),
	  m_overlay(context.font_regular, context.font_medieval, context.ui_widgets[ui_widgets::overlay_panel]),
	  m_autotest_spec(std::move(autotest_spec))
{
	m_boxes.add(m_username);
	m_boxes.add(m_password);
	m_boxes.add(m_confirm);
	m_boxes.add(m_email);
	m_boxes.activate(0);
}

void account_create_screen::handle_event(const event& incoming)
{
	if (incoming.type == event_type::mouse_move)
	{
		m_mouse_x = incoming.x;
		m_mouse_y = incoming.y;
	}

	// the overlay is modal: while visible it consumes everything
	if (m_overlay.handle_event(incoming))
	{
		return;
	}

	if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
	{
		on_cancel();
		return;
	}

	if (m_boxes.handle_event(incoming))
	{
		return;
	}

	if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
	{
		switch (button_at(incoming.x, incoming.y))
		{
		case 0:
			on_create();
			break;
		case 1:
			on_clear();
			break;
		case 2:
			on_cancel();
			break;
		default:
			break;
		}
	}
}

void account_create_screen::on_create()
{
	// client-side convenience checks only; the server re-validates everything
	if (m_username.get_value().empty() || m_password.get_value().empty())
	{
		m_overlay.show_message(lang::get("account.title"), lang::get("account.error_required"));
		return;
	}
	if (m_password.get_value() != m_confirm.get_value())
	{
		m_overlay.show_message(lang::get("account.title"), lang::get("account.error_mismatch"));
		return;
	}

	hb::shared::net::tcp_socket socket;
	if (!socket.connect_begin(login_server_host, hb::shared::net::login_server_port))
	{
		finish_request("account.error_connect", false);
		return;
	}
	m_connection.emplace(std::move(socket));

	hb::shared::net::account_create_request request;
	request.name = m_username.get_value();
	request.password = m_password.get_value();
	request.email = m_email.get_value();
	m_connection->queue_message(request.serialize());

	m_awaiting_response = true;
	m_awaiting_elapsed = 0.0;
	m_overlay.show_busy(lang::get("account.title"), lang::get("account.creating"));
}

void account_create_screen::finish_request(std::string_view lang_id, bool success)
{
	m_awaiting_response = false;
	if (m_connection.has_value())
	{
		m_connection->close();
		m_connection.reset();
	}

#ifdef DEF_CLAUDE_TESTING
	// the autotest path reports through the log for the automation to verify
	if (!m_autotest_spec.empty())
	{
		log::info("account autotest result: {} ({})", lang_id, success ? "success" : "failure");
	}
#endif

	if (success)
	{
		m_overlay.show_message(lang::get("account.title"), lang::get(lang_id),
		                       [this]() { m_context.manager.set_screen<main_menu_screen>(); });
	}
	else
	{
		m_overlay.show_message(lang::get("account.title"), lang::get(lang_id));
	}
}

void account_create_screen::on_clear()
{
	m_username.clear();
	m_password.clear();
	m_confirm.clear();
	m_email.clear();
	m_boxes.activate(0);
}

void account_create_screen::on_cancel()
{
	if (m_awaiting_response)
	{
		return; // a request is in flight; the overlay owns the screen
	}
	m_context.manager.set_screen<main_menu_screen>();
}

void account_create_screen::update(double step_seconds)
{
	m_boxes.update(step_seconds);
	m_overlay.update(step_seconds);

#ifdef DEF_CLAUDE_TESTING
	// agent autotest: fill the fields and press Create through the real path
	if (!m_autotest_spec.empty() && !m_autotest_fired)
	{
		m_autotest_fired = true;
		std::vector<std::string> parts;
		std::string current;
		for (const char character : m_autotest_spec)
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
		m_username.set_value(!parts.empty() ? parts[0] : "");
		m_password.set_value(parts.size() > 1 ? parts[1] : "");
		m_confirm.set_value(parts.size() > 1 ? parts[1] : "");
		m_email.set_value(parts.size() > 2 ? parts[2] : "");
		on_create();
	}
#endif

	if (!m_awaiting_response)
	{
		return;
	}
	m_awaiting_elapsed += step_seconds;

	std::vector<hb::shared::net::message> received;
	const bool alive = m_connection->pump_receive(received);
	for (const auto& incoming : received)
	{
		const auto response = hb::shared::net::account_create_response::deserialize(incoming);
		if (!response.has_value())
		{
			continue;
		}
		switch (response->result)
		{
		case hb::shared::net::account_create_result::ok:
			finish_request("account.created", true);
			break;
		case hb::shared::net::account_create_result::name_taken:
			finish_request("account.error_name_taken", false);
			break;
		case hb::shared::net::account_create_result::invalid_input:
			finish_request("account.error_invalid", false);
			break;
		case hb::shared::net::account_create_result::server_error:
		default:
			finish_request("account.error_server", false);
			break;
		}
		return;
	}

	if (!alive || !m_connection->flush())
	{
		finish_request("account.error_connect", false);
		return;
	}
	if (m_awaiting_elapsed >= response_timeout_seconds)
	{
		finish_request("account.error_connect", false);
	}
}

void account_create_screen::render(renderer& target)
{
	target.clear(background_color);
	m_context.ui_screens[ui_screens::account].draw(target, 0, 0, 0);

	draw_panel(target, panel_area);

	// the original's calligraphic sprite font carries screen titles
	font& title_font = m_context.font_medieval;
	const std::string_view title = lang::get("account.title");
	title_font.draw_text_shadowed(target, title,
	                              panel_area.x + (panel_area.width - title_font.measure_text(title)) / 2,
	                              title_y, title_color, title_shadow_color);

	font& regular = m_context.font_regular;
	const std::string_view labels[4] = {lang::get("account.username"), lang::get("account.password"),
	                                    lang::get("account.confirm_password"), lang::get("account.email")};
	for (int i = 0; i < 4; ++i)
	{
		regular.draw_text_shadowed(target, labels[i], field_x, field_ys[i] - label_to_box,
		                           label_color, label_shadow_color);
	}

	m_boxes.render(target);

	// create / clear / cancel from the button atlas, (idle, hover) pairs
	const int hovered = button_at(m_mouse_x, m_mouse_y);
	sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
	const std::size_t frame_pairs[3] = {ui_widgets::create_idle, ui_widgets::clear_idle,
	                                    ui_widgets::cancel_idle};
	for (int i = 0; i < 3; ++i)
	{
		const std::size_t frame = frame_pairs[i] + ((hovered == i) ? 1 : 0);
		buttons.draw(target, frame, button_xs[i], button_y);
	}

	m_overlay.render(target);
}

} // namespace hb::client
