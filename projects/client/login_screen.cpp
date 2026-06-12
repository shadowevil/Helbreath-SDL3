#include "login_screen.h"

#include "asset_ids.h"
#include "character_select_screen.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "screen_manager.h"

#include "shared/net/ports.h"
#include "shared/net/timing.h"
#include "shared/util/claude_testing.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};

// original geometry (SCREENX/SCREENY normalized away):
// plate frame at (39,121); the original ramped it in with its 25% additive blend
// over frame counts 15..20 - approximated with an alpha ramp at nominal 60 fps
constexpr int plate_x = 39;
constexpr int plate_y = 121;
constexpr double plate_fade_start_seconds = 15.0 / 60.0;
constexpr double plate_fade_end_seconds = 20.0 / 60.0;

// input fields (Game.cpp:24700+): account at (180,162), password at (180,185),
// both capped at 10 characters (11 including the original's terminator).
// box rects tuned to the plate's recessed strips (user-verified alignment)
constexpr rect account_bounds{171, 158, 150, 20};
constexpr rect password_bounds{171, 181, 150, 20};
constexpr std::size_t field_max = 10;

// the plate's baked Connect / Cancel labels light up with hover overlay frames;
// hit boxes from the original (Game.cpp:24740+)
constexpr rect connect_box{80, 280, 84, 23};
constexpr rect cancel_box{258, 280, 70, 23};

// no artificial pacing: stages advance the moment the real event lands; only
// silence times out (shared/net/timing.h so every connection feels identical)
constexpr double waiting_timeout_seconds = hb::shared::net::request_timeout_seconds;

// the login server lives on loopback during development; the client config file
// arrives with the cache/login slice
constexpr const char* login_server_host = "127.0.0.1";

bool inside(const rect& area, int x, int y)
{
	return x >= area.x && x <= area.x + area.width && y >= area.y && y <= area.y + area.height;
}

std::uint8_t plate_alpha(double elapsed)
{
	if (elapsed < plate_fade_start_seconds)
	{
		return 0;
	}
	if (elapsed >= plate_fade_end_seconds)
	{
		return 255;
	}
	const double progress = (elapsed - plate_fade_start_seconds) /
	                        (plate_fade_end_seconds - plate_fade_start_seconds);
	return static_cast<std::uint8_t>(std::clamp(progress, 0.0, 1.0) * 255.0);
}

} // namespace

login_screen::login_screen(screen_context& context, std::string autotest_spec)
	: screen(context),
	  m_account(account_bounds, context.font_regular, false, field_max),
	  m_password(password_bounds, context.font_regular, true, field_max),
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
	if (incoming.type == event_type::mouse_move)
	{
		m_mouse_x = incoming.x;
		m_mouse_y = incoming.y;
	}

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
		if (inside(connect_box, incoming.x, incoming.y))
		{
			on_connect();
		}
		else if (inside(cancel_box, incoming.x, incoming.y))
		{
			on_cancel();
		}
	}
}

void login_screen::on_connect()
{
	if (m_stage != stage::idle)
	{
		return;
	}
	if (m_account.get_value().empty() || m_password.get_value().empty())
	{
		m_overlay.show_message(lang::get("login.title"), lang::get("login.error_required"));
		return;
	}

	hb::shared::net::tcp_socket socket;
	if (!socket.connect_begin(login_server_host, hb::shared::net::login_server_port))
	{
		m_overlay.show_message(lang::get("login.title"), lang::get("account.error_connect"));
		return;
	}
	m_connection.emplace(std::move(socket));

	m_stage = stage::connecting;
	m_stage_elapsed = 0.0;
	m_overlay.show_busy(lang::get("login.title"), lang::get("login.connecting"));
}

void login_screen::fail_connection()
{
	m_stage = stage::idle;
	if (m_connection.has_value())
	{
		m_connection->close();
		m_connection.reset();
	}
	m_overlay.show_message(lang::get("login.title"), lang::get("account.error_connect"));
}

void login_screen::advance_stage()
{
	m_stage_elapsed = 0.0;
	switch (m_stage)
	{
	case stage::connecting:
	{
		// the credential request: the server verifies and answers with the
		// account's character list
		hb::shared::net::login_request request;
		request.name = m_account.get_value();
		request.password = m_password.get_value();
		m_connection->queue_message(request.serialize());
		m_stage = stage::waiting;
		m_overlay.show_busy(lang::get("login.title"), lang::get("login.waiting"));
		break;
	}
	case stage::waiting:
		// leaves on the server's response (update pump), not on a timer
		break;
	case stage::connected:
		m_stage = stage::idle;
		m_overlay.hide();
		if (m_connection.has_value())
		{
			m_connection->close();
			m_connection.reset();
		}
		m_context.manager.set_screen<character_select_screen>();
		break;
	case stage::idle:
	default:
		break;
	}
}

void login_screen::on_cancel()
{
	if (m_stage != stage::idle)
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

	if (m_stage == stage::idle)
	{
		return;
	}
	m_stage_elapsed += step_seconds;

	// keep the connection pumped so a dropped server surfaces immediately
	std::vector<hb::shared::net::message> received;
	if (m_connection.has_value() && (!m_connection->pump_receive(received) || !m_connection->flush()))
	{
		fail_connection();
		return;
	}

	// the server's verdict ends the waiting stage
	for (const auto& incoming : received)
	{
		const auto response = hb::shared::net::login_response::deserialize(incoming);
		if (!response.has_value() || m_stage != stage::waiting)
		{
			continue;
		}
		if (response->result == hb::shared::net::login_result::ok)
		{
			m_context.session.account = m_account.get_value();
			m_context.session.password = m_password.get_value();
			m_context.session.characters = response->characters;
			m_stage = stage::connected;
			advance_stage(); // straight to character select - no artificial hold
		}
		else
		{
			m_stage = stage::idle;
			if (m_connection.has_value())
			{
				m_connection->close();
				m_connection.reset();
			}
			m_overlay.show_message(lang::get("login.title"), lang::get("login.failed_credentials"));
		}
		return;
	}

	// the connecting stage ends the instant the handshake settles
	if (m_stage == stage::connecting && m_connection.has_value() && m_connection->is_established())
	{
		advance_stage();
		return;
	}

	// no fixed durations anywhere; only a silent server times out
	if (m_stage_elapsed >= waiting_timeout_seconds)
	{
		fail_connection();
	}
}

void login_screen::render(renderer& target)
{
	target.clear(background_color);
	m_context.ui_screens[ui_screens::login].draw(target, 0, 0, 0);

	const std::uint8_t alpha = plate_alpha(m_elapsed);
	if (alpha > 0)
	{
		sprite& login_art = m_context.ui_widgets[ui_widgets::login_dialog];
		login_art.draw_tinted(target, ui_widgets::login_plate, plate_x, plate_y,
		                      color{255, 255, 255, alpha});
		if (alpha == 255)
		{
			m_boxes.render(target);

			if (inside(connect_box, m_mouse_x, m_mouse_y))
			{
				login_art.draw(target, ui_widgets::login_connect_hover, connect_box.x, connect_box.y);
			}
			else if (inside(cancel_box, m_mouse_x, m_mouse_y))
			{
				login_art.draw(target, ui_widgets::login_cancel_hover, cancel_box.x, cancel_box.y);
			}
		}
	}

	m_overlay.render(target);
}

} // namespace hb::client
