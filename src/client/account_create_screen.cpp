#include "account_create_screen.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "screen_manager.h"
#include "ui_colors.h"

#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
	namespace
	{

		constexpr color background_color{0, 0, 0, 255};
		constexpr color label_color = ui_colors::gold_label;
		constexpr color label_shadow_color = ui_colors::text_shadow;

		// layout: the panel sits right of center so the background art stays visible
		constexpr rect panel_area{310, 84, 300, 330};

		constexpr int field_x = 340;
		constexpr int field_width = 240;
		constexpr int field_height = 20;
		constexpr int label_to_box = 16;
		constexpr std::array<int, 4> field_ys{146, 194, 242, 290}; // box tops; labels sit above

		// Create / Clear / Cancel as kit L buttons (74x17), centered row near the bottom of the panel
		constexpr int button_width = 74;
		constexpr int button_height = 17;
		constexpr int button_y = 374;
		constexpr std::array<int, 3> button_xs{337, 423, 509};

		// field caps come from the wire format - the textboxes physically cannot overfill it
		constexpr std::size_t username_max = hb::shared::net::account_name_size;
		constexpr std::size_t password_max = hb::shared::net::account_password_size;
		constexpr std::size_t email_max = hb::shared::net::account_email_size;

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

	account_create_screen::account_create_screen(screen_context& context)
		: screen(context),
		  m_username(rect{field_x, field_ys[0], field_width, field_height}, context.font_regular, false, username_max),
		  m_password(rect{field_x, field_ys[1], field_width, field_height}, context.font_regular, true, password_max),
		  m_confirm(rect{field_x, field_ys[2], field_width, field_height}, context.font_regular, true, password_max),
		  m_email(rect{field_x, field_ys[3], field_width, field_height}, context.font_regular, false, email_max),
		  m_overlay(context.font_regular, context.font_title, context.ui_widgets[ui_widgets::content_box])
	{
		m_boxes.add(m_username);
		m_boxes.add(m_password);
		m_boxes.add(m_confirm);
		m_boxes.add(m_email);
		m_boxes.activate(0);
	}

	void account_create_screen::handle_event(const event& incoming)
	{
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
				m_context.audio.play_ui_click();
				on_create();
				break;
			case 1:
				m_context.audio.play_ui_click();
				on_clear();
				break;
			case 2:
				m_context.audio.play_ui_click();
				on_cancel();
				break;
			default:
				break;
			}
		}
	}

	void account_create_screen::on_create()
	{
		if (m_request.active())
		{
			return;
		}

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

		hb::shared::net::account_create_request request;
		request.name = m_username.get_value();
		request.password = m_password.get_value();
		request.email = m_email.get_value();
		if (!m_request.begin(request.serialize()))
		{
			finish_request("account.error_connect", false);
			return;
		}
		m_overlay.show_busy(lang::get("account.title"), lang::get("account.creating"));
	}

	void account_create_screen::finish_request(std::string_view lang_id, bool success)
	{
		m_request.finish();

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
		if (m_request.active())
		{
			return; // a request is in flight; the overlay owns the screen
		}
		m_context.manager.set_screen<main_menu_screen>();
	}

	void account_create_screen::update(double step_seconds)
	{
		m_boxes.update(step_seconds);
		m_overlay.update(step_seconds);

		std::vector<hb::shared::net::message> received;
		const server_request::status state = m_request.update(step_seconds, received);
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

		if (state == server_request::status::failed)
		{
			finish_request("account.error_connect", false);
		}
	}

	void account_create_screen::render(renderer& target)
	{
		target.clear(background_color);
		// 16:9 backdrop, cover-fit to fill the whole window (full image at 16:9, central 4:3 region at 4:3)
		m_context.ui_screens[ui_screens::account].draw_screen_cover(target, 0);

		// the content-box panel (thick frame + header 2 + label) holds the form
		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		// the plate stretches to the title it is about to carry (content_box.h), so a long one is never clipped
		draw_content_box(target, box, panel_area,
		                 content_box_style{.thick_frame = true, .header = 2, .show_label = true,
		                                   .label_min_width = content_box_title_plate_width(
		                                       box, m_context.font_title, lang::get("account.title")),
		                                   .bottom_ornament = true});

		// the screen title, centered on the header's label plate
		draw_content_box_title(target, box, panel_area, m_context.font_title, lang::get("account.title"));

		font& regular = m_context.font_regular;
		const std::array<std::string_view, 4> labels{lang::get("account.username"), lang::get("account.password"),
		                                       lang::get("account.confirm_password"), lang::get("account.email")};
		for (int i = 0; i < 4; ++i)
		{
			regular.draw_text_shadowed(target, labels[i], field_x, field_ys[i] - label_to_box,
			                           label_color, label_shadow_color);
		}

		m_boxes.render(target);

		// Create / Clear / Cancel as kit L buttons (in the buttons atlas), hover-lit with a centered label
		const int hovered = button_at(m_context.mouse_x, m_context.mouse_y);
		sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
		const std::array<std::string_view, 3> button_labels{lang::get("account.button_create"),
		                                                lang::get("account.button_clear"),
		                                                lang::get("account.button_cancel")};
		for (int i = 0; i < 3; ++i)
		{
			draw_kit_button(target, buttons, m_context.font_label,
			                rect{button_xs[i], button_y, button_width, button_height}, button_labels[i],
			                ui_widgets::kit_btn_l_normal, hovered == i, false);
		}

		m_overlay.render(target);
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<agent_widget> account_create_screen::agent_widgets()
	{
		// same rects button_at / the text boxes hit-test against, same lang.json strings render draws
		const bool live = !m_overlay.is_active(); // the modal overlay swallows everything while it is up
		std::vector<agent_widget> out;
		const std::array<std::string_view, 4> field_ids{"account_create.account", "account_create.password",
		                                            "account_create.confirm", "account_create.email"};
		const std::array<std::string_view, 4> field_labels{lang::get("account.username"), lang::get("account.password"),
		                                                    lang::get("account.confirm_password"),
		                                                    lang::get("account.email")};
		const std::array<const text_box*, 4> fields{&m_username, &m_password, &m_confirm, &m_email};
		for (int i = 0; i < 4; ++i)
		{
			add_widget_value(out, std::string(field_ids[i]), widget_kind::text_field, field_labels[i],
			                 fields[i]->bounds(), field_value(fields[i]->get_value(), fields[i]->is_masked()),
			                 live);
		}
		const std::array<std::string_view, 3> button_ids{"account_create.create", "account_create.clear",
		                                             "account_create.cancel"};
		const std::array<std::string_view, 3> button_labels{lang::get("account.button_create"),
		                                                    lang::get("account.button_clear"),
		                                                    lang::get("account.button_cancel")};
		for (int i = 0; i < 3; ++i)
		{
			add_widget(out, std::string(button_ids[i]), widget_kind::button, button_labels[i],
			           rect{button_xs[i], button_y, button_width, button_height}, live);
		}
		set_widget_owner(out, 0, "screen:account_create");
		return out;
	}
#endif

} // namespace hb::client
