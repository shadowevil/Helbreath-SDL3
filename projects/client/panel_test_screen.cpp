#include "panel_test_screen.h"

#ifdef DEF_CLAUDE_TESTING

#include "asset_ids.h"
#include "content_box.h"
#include "main_menu_screen.h"
#include "screen_manager.h"
#include "settings_dialog.h"

#include <array>
#include <cstddef>
#include <memory>
#include <string_view>

namespace hb::client
{
namespace
{

constexpr color backdrop_color{30, 30, 36, 255};
constexpr color caption_color{214, 206, 188, 255};
constexpr color caption_shadow{12, 10, 8, 255};

struct demo_panel
{
	rect area;
	content_box_style style;
	std::string_view caption;
};

// the three demo panels (small / medium / large), each with a close button to exercise
const std::array<demo_panel, 3>& panels()
{
	static const std::array<demo_panel, 3> list = {{
		{rect{105, 70, 430, 165},
		 content_box_style{.thick_frame = false, .header = 1, .show_label = false, .bottom_ornament = true,
		                   .close_button = true},
		 "Large - thin frame + header 1"},
		{rect{40, 300, 245, 115},
		 content_box_style{.thick_frame = true, .header = 2, .show_label = true, .bottom_ornament = true,
		                   .close_button = true},
		 "Medium - thick + header 2 + label"},
		{rect{410, 305, 180, 110},
		 content_box_style{.thick_frame = true, .header = 0, .show_label = false, .bottom_ornament = true,
		                   .close_button = true, .close_disabled = true},
		 "Small - thick frame (close disabled)"},
	}};
	return list;
}

} // namespace

void panel_test_screen::handle_event(const event& incoming)
{
	if (m_dialogs.handle_event(incoming, m_context))
	{
		return; // the settings dialog took it
	}
	sprite& box = m_context.ui_widgets[ui_widgets::content_box];

	const auto close_hit = [&](int x, int y) -> int
	{
		for (std::size_t i = 0; i < panels().size(); ++i)
		{
			if (m_visible[i] && panels()[i].style.close_button && !panels()[i].style.close_disabled
			    && content_box_close_rect(box, panels()[i].area).contains(x, y))
			{
				return static_cast<int>(i);
			}
		}
		return -1;
	};

	switch (incoming.type)
	{
	case event_type::key_down:
		if (incoming.key == key_code::escape)
		{
			m_context.manager.set_screen<main_menu_screen>();
		}
		else if (incoming.key == key_code::r) // reset hidden panels
		{
			m_visible[0] = m_visible[1] = m_visible[2] = true;
		}
		break;
	case event_type::mouse_move:
		m_close_hover = close_hit(incoming.x, incoming.y);
		break;
	case event_type::mouse_button_down:
		if (incoming.button == mouse_button::left)
		{
			m_close_press = close_hit(incoming.x, incoming.y);
		}
		break;
	case event_type::mouse_button_up:
		if (incoming.button == mouse_button::left && m_close_press >= 0)
		{
			const int pressed = m_close_press;
			m_close_press = -1;
			if (close_hit(incoming.x, incoming.y) == pressed) // released on the same button -> close
			{
				m_visible[static_cast<std::size_t>(pressed)] = false;
			}
		}
		break;
	default:
		break;
	}
}

void panel_test_screen::update(double step_seconds)
{
	if (!m_dialog_opened)
	{
		m_dialogs.register_dialog(dialog_id::settings,
		                          [this]() { return std::make_unique<settings_dialog>(m_context); });
		m_dialogs.open(dialog_id::settings);
		if (dialog* settings = m_dialogs.find(dialog_id::settings); settings != nullptr)
		{
			settings->select_tab(1); // dev screen opens on Graphics to exercise the rich controls
		}
		m_dialog_opened = true;
	}
	m_dialogs.update(step_seconds, m_context);
}

void panel_test_screen::render(renderer& target)
{
	target.clear(backdrop_color);
	sprite& box = m_context.ui_widgets[ui_widgets::content_box];
	font& body = m_context.font_regular;

	for (std::size_t i = 0; i < panels().size(); ++i)
	{
		if (!m_visible[i])
		{
			continue;
		}
		content_box_style style = panels()[i].style;
		if (style.close_button)
		{
			style.close_state = (m_close_press == static_cast<int>(i))   ? 2
			                    : (m_close_hover == static_cast<int>(i)) ? 1
			                                                             : 0;
		}
		draw_content_box(target, box, panels()[i].area, style);
		body.draw_text_shadowed(target, panels()[i].caption, panels()[i].area.x,
		                        panels()[i].area.y + panels()[i].area.height + 22, caption_color, caption_shadow);
	}

	body.draw_text_shadowed(target, "click a close button to hide a panel - R resets", 12, 462, caption_color,
	                        caption_shadow);

	// the dialog system on top: the Settings window exercises the tabs, scrollbar, dropdowns + toggles
	m_dialogs.render_under_hud(target, m_context);
	m_dialogs.render_over_hud(target, m_context);
	m_dialogs.render_tooltip_overlay(target, m_context); // item tooltips moved to their own pass (drawn last)
}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
