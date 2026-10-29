#include "account_create_screen.h"

#include "ui_slots.h"
#include "content_box.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "screen_manager.h"
#include "sound_manager.h"

#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	account_create_screen::account_create_screen(screen_context& context)
		: screen(context),
		  m_username(rect{field_x, field_ys[0], field_width, field_height}, context.font_general, false, username_max),
		  m_password(rect{field_x, field_ys[1], field_width, field_height}, context.font_general, true, password_max),
		  m_confirm(rect{field_x, field_ys[2], field_width, field_height}, context.font_general, true, password_max),
		  m_email(rect{field_x, field_ys[3], field_width, field_height}, context.font_general, false, email_max),
		  m_overlay(context)
	{
		m_boxes.add(m_username);
		m_boxes.add(m_password);
		m_boxes.add(m_confirm);
		m_boxes.add(m_email);
		m_boxes.activate(0);
		m_password_hint = lang::format("account.password_hint", {std::to_string(password_max)});
		m_password_hint_x = field_x + field_width - context.font_general.measure_text(m_password_hint);
		for (std::size_t i = 0; i < m_buttons.size(); ++i)
		{
			m_buttons[i].place(button_xs[i], button_y);
		}
	}

	void account_create_screen::handle_event(const event& incoming)
	{
		// the overlay is modal: while visible it consumes everything
		if (m_overlay.is_active())
		{
			cancel_controls_press();
			m_overlay.handle_event(incoming);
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

		// each button fires on a release inside its own press (and plays its own click)
		for (std::size_t i = 0; i < m_buttons.size(); ++i)
		{
			bool activated = false;
			m_buttons[i].handle_event(incoming, m_context.audio, activated);
			if (activated)
			{
				activate(static_cast<form_button>(i)); // Cancel replaces this screen: nothing below may touch it
				return;
			}
		}
	}

	void account_create_screen::activate(form_button button)
	{
		switch (button)
		{
		case button_create:
			on_create();
			break;
		case button_clear:
			on_clear();
			break;
		case button_cancel:
			on_cancel();
			break;
		default:
			break;
		}
	}

	void account_create_screen::cancel_controls_press()
	{
		for (kit_button& button : m_buttons)
		{
			button.cancel_press();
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
		const auto sign = [request](std::int32_t window_offset) mutable
		{
			request.build =
				hb::shared::net::make_build_token(hb::shared::net::account_create_request::id, window_offset);
			return request.serialize();
		};
		if (!m_request.begin_signed(sign, m_context.session))
		{
			finish_request("account.error_connect", false);
			return;
		}
		// the wait's Cancel drops the request (a late answer has no connection to arrive on); the form stays filled
		m_overlay.show_busy(lang::get("account.title"), lang::get("account.creating"), [this]() { m_request.finish(); });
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
			if (response->result == hb::shared::net::account_create_result::clock_skew)
			{
				const auto retry = m_request.retry_after_skew(response->server_window);
				if (retry == server_request::skew_retry::retried)
				{
					return; // resent once with the server's window
				}
				if (retry == server_request::skew_retry::connect_failed)
				{
					finish_request("account.error_connect", false);
					return;
				}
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
			case hb::shared::net::account_create_result::build_mismatch:
			case hb::shared::net::account_create_result::clock_skew:
				finish_request("login.error_build_mismatch", false);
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
		target.clear(ui_colors::screen_backdrop);
		m_context.ui_screens[ui_screens::account].draw_screen_cover(target, 0);

		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		// the plate stretches to the title it carries (content_box.h), so a long one is never clipped
		const title_plate plate =
			content_box_title_plate(box, m_context.font_title, lang::get("account.title"), panel_area.width);
		draw_content_box(target, box, panel_area,
		                 content_box_style{.thick_frame = true, .header = 2, .show_label = true,
		                                   .label_min_width = plate.plate_w, .label_extra_height = plate.extra_h,
		                                   .bottom_ornament = true});
		draw_content_box_title(target, box, panel_area, m_context.font_title, plate);

		font& regular = m_context.font_general;
		const std::array<std::string_view, field_count> labels{
			lang::get("account.username"), lang::get("account.password"), lang::get("account.confirm_password"),
			lang::get("account.email")};
		const std::array<const text_box*, field_count> fields{&m_username, &m_password, &m_confirm, &m_email};
		constexpr field_label_style front_end_label{.shadowed = true};
		for (std::size_t i = 0; i < field_count; ++i)
		{
			draw_field_label_above(target, regular, labels[i], fields[i]->bounds(), front_end_label);
		}
		// the password rule's hint shares the label's line, right-aligned to the field
		regular.draw_text_shadowed(target, m_password_hint, m_password_hint_x,
		                           field_label_above_y(regular, m_password.bounds()), ui_colors::panel_hint,
		                           ui_colors::text_shadow);

		m_boxes.render(target);

		sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
		for (std::size_t i = 0; i < m_buttons.size(); ++i)
		{
			m_buttons[i].render(target, buttons, m_context.font_general_label, lang::get(button_label_ids[i]));
		}

		m_overlay.render(target);
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<agent_widget> account_create_screen::agent_widgets()
	{
		// the same seated buttons and text boxes the pointer hits, the same lang.json strings render draws
		const bool live = !m_overlay.is_active(); // the modal overlay swallows everything while it is up
		std::vector<agent_widget> out;
		const std::array<std::string_view, field_count> field_ids{"account_create.account", "account_create.password",
		                                                          "account_create.confirm", "account_create.email"};
		const std::array<std::string_view, field_count> field_labels{
			lang::get("account.username"), lang::get("account.password"), lang::get("account.confirm_password"),
			lang::get("account.email")};
		const std::array<const text_box*, field_count> fields{&m_username, &m_password, &m_confirm, &m_email};
		for (std::size_t i = 0; i < field_count; ++i)
		{
			add_widget_value(out, std::string(field_ids[i]), widget_kind::text_field, field_labels[i],
			                 fields[i]->bounds(), field_value(fields[i]->get_value(), fields[i]->is_masked()),
			                 live);
		}
		const std::array<std::string_view, button_count> button_ids{"account_create.create", "account_create.clear",
		                                                            "account_create.cancel"};
		for (std::size_t i = 0; i < m_buttons.size(); ++i)
		{
			add_widget(out, std::string(button_ids[i]), widget_kind::button, lang::get(button_label_ids[i]),
			           m_buttons[i].bounds(), live);
		}
		set_widget_owner(out, 0, "screen:account_create");
		m_overlay.agent_widgets(out);
		return out;
	}
#endif

} // namespace hb::client
