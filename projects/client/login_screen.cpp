#include "login_screen.h"

#include "asset_ids.h"
#include "character_select_screen.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "panel.h"
#include "screen_manager.h"

#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"

#include <cstdint>
#include <vector>

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};

// original geometry (SCREENX/SCREENY normalized away): plate frame at (39,121),
// revealed with the original's 25% additive ramp (panel.h ramp constants)
constexpr int plate_x = 39;
constexpr int plate_y = 121;

// input fields (Game.cpp:24700+): account at (180,162), password at (180,185),
// caps from the shared wire format. Box rects tuned to the plate's recessed
// strips (user-verified alignment)
constexpr rect account_bounds{171, 158, 150, 20};
constexpr rect password_bounds{171, 181, 150, 20};

// the plate's baked Connect / Cancel labels light up with hover overlay frames;
// hit boxes from the original (Game.cpp:24740+)
constexpr rect connect_box{80, 280, 84, 23};
constexpr rect cancel_box{258, 280, 70, 23};

} // namespace

login_screen::login_screen(screen_context& context, std::string autotest_spec)
	: screen(context),
	  m_account(account_bounds, context.font_regular, false, hb::shared::net::account_name_size),
	  m_password(password_bounds, context.font_regular, true,
	             hb::shared::net::account_password_size),
	  m_overlay(context.font_regular, context.font_medieval,
	            context.ui_widgets[ui_widgets::overlay_panel]),
	  m_autotest_spec(std::move(autotest_spec))
{
	m_boxes.add(m_account);
	m_boxes.add(m_password);
	m_boxes.activate(0);
}

void login_screen::handle_event(const event& incoming)
{
	// the overlay is modal: connection stages and messages consume everything
	if (m_overlay.handle_event(incoming))
	{
		return;
	}

	if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
	{
		on_cancel();
		return;
	}
	if (incoming.type == event_type::key_down && incoming.key == key_code::enter)
	{
		on_connect();
		return;
	}

	if (m_boxes.handle_event(incoming))
	{
		return;
	}

	if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
	{
		if (connect_box.contains(incoming.x, incoming.y))
		{
			on_connect();
		}
		else if (cancel_box.contains(incoming.x, incoming.y))
		{
			on_cancel();
		}
	}
}

void login_screen::on_connect()
{
	if (m_request.active())
	{
		return;
	}
	if (m_account.get_value().empty() || m_password.get_value().empty())
	{
		m_overlay.show_message(lang::get("login.title"), lang::get("login.error_required"));
		return;
	}

	// the credential request: the server verifies and answers with the account's
	// character list (it buffers until the background handshake settles)
	hb::shared::net::login_request request;
	request.name = m_account.get_value();
	request.password = m_password.get_value();
	if (!m_request.begin(request.serialize()))
	{
		m_overlay.show_message(lang::get("login.title"), lang::get("account.error_connect"));
		return;
	}
	m_waiting_shown = false;
	m_overlay.show_busy(lang::get("login.title"), lang::get("login.connecting"));
}

void login_screen::on_cancel()
{
	if (m_request.active())
	{
		return;
	}
	m_context.manager.set_screen<main_menu_screen>();
}

void login_screen::update(double step_seconds)
{
	m_elapsed += step_seconds;
	m_boxes.update(step_seconds);
	m_overlay.update(step_seconds);

#ifdef DEF_CLAUDE_TESTING
	// agent autotest: fill the fields and press Connect through the real path
	if (!m_autotest_spec.empty() && !m_autotest_fired)
	{
		m_autotest_fired = true;
		const std::size_t comma = m_autotest_spec.find(',');
		m_account.set_value(m_autotest_spec.substr(0, comma));
		m_password.set_value((comma != std::string::npos) ? m_autotest_spec.substr(comma + 1) : "");
		on_connect();
	}
#endif

	std::vector<hb::shared::net::message> received;
	const server_request::status state = m_request.update(step_seconds, received);

	// the server's verdict ends the wait
	for (const auto& incoming : received)
	{
		const auto response = hb::shared::net::login_response::deserialize(incoming);
		if (!response.has_value())
		{
			continue;
		}
		m_request.finish();
		if (response->result == hb::shared::net::login_result::ok)
		{
			m_context.session.account = m_account.get_value();
			m_context.session.password = m_password.get_value();
			m_context.session.characters = response->characters;
			m_overlay.hide();
			m_context.manager.set_screen<character_select_screen>();
		}
		else
		{
			m_overlay.show_message(lang::get("login.title"), lang::get("login.failed_credentials"));
		}
		return;
	}

	if (state == server_request::status::failed)
	{
		m_overlay.show_message(lang::get("login.title"), lang::get("account.error_connect"));
		return;
	}

	// the Connecting stage ends the instant the handshake settles
	if (state == server_request::status::awaiting && !m_waiting_shown)
	{
		m_waiting_shown = true;
		m_overlay.show_busy(lang::get("login.title"), lang::get("login.waiting"));
	}
}

void login_screen::render(renderer& target)
{
	target.clear(background_color);
	m_context.ui_screens[ui_screens::login].draw(target, 0, 0, 0);

	const std::uint8_t alpha = ramp_alpha(m_elapsed, original_overlay_fade_start_seconds,
	                                      original_overlay_fade_end_seconds);
	if (alpha > 0)
	{
		sprite& login_art = m_context.ui_widgets[ui_widgets::login_dialog];
		login_art.draw_tinted(target, ui_widgets::login_plate, plate_x, plate_y,
		                      color{255, 255, 255, alpha});
		if (alpha == 255)
		{
			m_boxes.render(target);

			if (connect_box.contains(m_context.mouse_x, m_context.mouse_y))
			{
				login_art.draw(target, ui_widgets::login_connect_hover, connect_box.x, connect_box.y);
			}
			else if (cancel_box.contains(m_context.mouse_x, m_context.mouse_y))
			{
				login_art.draw(target, ui_widgets::login_cancel_hover, cancel_box.x, cancel_box.y);
			}
		}
	}

	m_overlay.render(target);
}

} // namespace hb::client
