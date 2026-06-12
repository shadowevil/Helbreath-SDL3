#include "main_menu_screen.h"

#include "account_create_screen.h"
#include "asset_ids.h"
#include "exit_screen.h"
#include "login_screen.h"
#include "screen_manager.h"

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};

// Button geometry from the original (Game.cpp:3243-3245, SCREENX/SCREENY normalized):
// all buttons span x 384..548; hover frames 1..3 draw at the button origin.
constexpr int button_count = 3;
constexpr int button_left = 384;
constexpr int button_right = 548;
constexpr int button_tops[button_count] = {177, 215, 254};
constexpr int button_bottoms[button_count] = {198, 236, 275};

constexpr int button_login = 1;
constexpr int button_new_account = 2;
constexpr int button_exit = 3;

int button_at(int x, int y)
{
	if (x < button_left || x > button_right)
	{
		return 0;
	}
	for (int i = 0; i < button_count; ++i)
	{
		if (y >= button_tops[i] && y <= button_bottoms[i])
		{
			return i + 1;
		}
	}
	return 0;
}

} // namespace

void main_menu_screen::handle_event(const event& incoming)
{
	switch (incoming.type)
	{
	case event_type::mouse_move:
	{
		const int hovered = button_at(incoming.x, incoming.y);
		if (hovered != 0)
		{
			m_focus = hovered; // sticky: leaving the buttons keeps the last focus
		}
		break;
	}
	case event_type::mouse_button_down:
		if (incoming.button == mouse_button::left)
		{
			const int clicked = button_at(incoming.x, incoming.y);
			if (clicked != 0)
			{
				m_focus = clicked;
				activate(clicked);
			}
		}
		break;
	case event_type::key_down:
		if (incoming.key == key_code::up)
		{
			m_focus = (m_focus <= 1) ? button_count : m_focus - 1;
		}
		else if (incoming.key == key_code::down)
		{
			m_focus = (m_focus >= button_count) ? 1 : m_focus + 1;
		}
		else if (incoming.key == key_code::enter)
		{
			activate(m_focus);
		}
		break;
	default:
		break;
	}
}

void main_menu_screen::activate(int button)
{
	switch (button)
	{
	case button_login:
		// the original's server-selection step is cut (scope decision) - straight in
		m_context.manager.set_screen<login_screen>();
		break;
	case button_new_account:
		m_context.manager.set_screen<account_create_screen>();
		break;
	case button_exit:
		m_context.manager.set_screen<exit_screen>();
		break;
	default:
		break;
	}
}

void main_menu_screen::update(double step_seconds)
{
	static_cast<void>(step_seconds);
}

void main_menu_screen::render(renderer& target)
{
	target.clear(background_color);
	m_context.ui_screens[ui_screens::main_menu].draw(target, 0, 0, 0);

	// hover frames light the focused button at its own origin (original behavior)
	if (m_focus >= 1 && m_focus <= button_count)
	{
		m_context.ui_widgets[ui_widgets::buttons].draw(
			target, ui_widgets::menu_login_hover + static_cast<std::size_t>(m_focus - 1),
			button_left, button_tops[m_focus - 1]);
	}
}

} // namespace hb::client
