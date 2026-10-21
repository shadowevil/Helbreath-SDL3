#include "login_screen.h"
#include "backdrop_flames.h"

#include "asset_ids.h"
#include "character_select_screen.h"
#include "content_box.h"
#include "content_cache.h"
#include "cover_fit.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "screen_manager.h"
#include "sound_manager.h"

#include "shared/game/sprite_sheet.h"
#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	std::filesystem::path login_screen::remembered_file(const std::filesystem::path& root)
	{
		return root / remembered_file_name;
	}

	std::string login_screen::read_remembered(const std::filesystem::path& root)
	{
		std::ifstream in(remembered_file(root));
		std::string name;
		if (in)
		{
			std::getline(in, name);
		}
		return name;
	}

	void login_screen::write_remembered(const std::filesystem::path& root, const std::string& name)
	{
		std::ofstream out(remembered_file(root), std::ios::trunc);
		if (out)
		{
			out << name;
		}
	}

	void login_screen::delete_remembered(const std::filesystem::path& root)
	{
		std::error_code ec;
		std::filesystem::remove(remembered_file(root), ec);
	}

	login_screen::login_screen(screen_context& context)
		: screen(context),
		  m_account(rect{field_x, account_field_y, field_width, field_height}, context.font_general, false,
		            hb::shared::net::account_name_size),
		  m_password(rect{field_x, password_field_y, field_width, field_height}, context.font_general, true,
		             hb::shared::net::account_password_size),
		  m_overlay(context)
	{
		m_boxes.add(m_account);
		m_boxes.add(m_password);
		m_boxes.activate(0);

		// Login / Return: a centred pair near the bottom of the panel
		kit_button::place_centred_pair(m_login, m_return, panel_area,
		                               button_y, button_gap);

		m_glow = make_glow(m_context.target, glow_texture_size);
		m_glow_size = glow_texture_size;

		int out_w = 0;
		int out_h = 0;
		m_context.target.get_output_size(out_w, out_h);
		build_effects(out_w, out_h);

		// prefill a remembered username and start the focus on the password field, ready to type
		m_remembered_name = read_remembered(m_context.asset_root);
		if (!m_remembered_name.empty())
		{
			m_account.set_value(m_remembered_name);
			m_remember = true;
			m_boxes.activate(password_box_index);
		}
	}

	rect login_screen::checkbox_rect()
	{
		return rect{checkbox_x, checkbox_y, checkbox_hit_size, checkbox_hit_size};
	}

	void login_screen::toggle_remember()
	{
		m_remember = !m_remember;
		if (m_remember)
		{
			m_remembered_name = m_account.get_value();
			write_remembered(m_context.asset_root, m_remembered_name);
		}
		else
		{
			m_remembered_name.clear();
			delete_remembered(m_context.asset_root);
		}
	}

	void login_screen::handle_event(const event& incoming)
	{
		// the overlay is modal: connection stages and messages consume everything
		if (m_overlay.is_active())
		{
			cancel_controls_press();
			m_overlay.handle_event(incoming);
			return;
		}

		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			on_return();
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

		// the checkbox and both buttons fire on a release inside their own press
		bool fired = false;
		m_remember_press.handle(incoming, checkbox_rect().contains(incoming.x, incoming.y), true, fired);
		if (fired)
		{
			toggle_remember();
		}
		m_login.handle_event(incoming, m_context.audio, fired);
		if (fired)
		{
			on_connect();
			return;
		}
		m_return.handle_event(incoming, m_context.audio, fired);
		if (fired)
		{
			on_return(); // leaves the screen
		}
	}

	void login_screen::cancel_controls_press()
	{
		m_remember_press.disarm();
		m_login.cancel_press();
		m_return.cancel_press();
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

		// the server verifies the credentials and answers with the account's character list
		hb::shared::net::login_request request;
		request.name = m_account.get_value();
		request.password = m_password.get_value();
		const auto sign = [request](std::int32_t window_offset) mutable
		{
			request.build = hb::shared::net::make_build_token(hb::shared::net::login_request::id, window_offset);
			return request.serialize();
		};
		if (!m_request.begin_signed(sign, m_context.session))
		{
			m_overlay.show_message(lang::get("login.title"), lang::get("account.error_connect"));
			return;
		}
		m_waiting_shown = false;
		m_overlay.show_busy(lang::get("login.title"), lang::get("login.connecting"), [this]() { cancel_login(); });
	}

	void login_screen::cancel_login()
	{
		// the player gave up the wait: drop both requests so a late answer has no connection to arrive on, and the
		// form is live again (the overlay hid itself before calling this)
		m_request.finish();
		m_cache_request.finish();
		m_fetching_cache = false;
	}

	void login_screen::begin_cache_sync()
	{
		// offer the hashes we hold; the server answers UNCHANGED or fresh bytes while the overlay stays up
		if (m_cache_request.begin(m_context.content
		                              .build_request(std::string(hb::shared::net::cache_default_locale),
		                                             cache_resources::char_select)
		                              .serialize()))
		{
			m_fetching_cache = true;
			return;
		}
		enter_character_select(); // could not open the cache request: proceed with the on-disk copy, if any
	}

	void login_screen::enter_character_select()
	{
		m_cache_request.finish();
		m_fetching_cache = false;
		m_overlay.hide();
		m_context.manager.set_screen<character_select_screen>();
	}

	void login_screen::on_return()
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
		if (m_dust)
		{
			m_dust->update(step_seconds);
		}

		// editing the account away from the remembered name forgets it (and clears the file)
		if (m_remember && m_account.get_value() != m_remembered_name)
		{
			m_remember = false;
			m_remembered_name.clear();
			delete_remembered(m_context.asset_root);
		}

		if (m_fetching_cache)
		{
			update_cache_sync(step_seconds);
			return;
		}
		update_login(step_seconds);
	}

	void login_screen::update_cache_sync(double step_seconds)
	{
		// an answer, a failure or a timeout all enter character select (the on-disk copy covers a miss), so
		// login never stalls on the cache
		std::vector<hb::shared::net::message> cache_received;
		const server_request::status cache_state = m_cache_request.update(step_seconds, cache_received);
		for (const auto& incoming : cache_received)
		{
			if (const auto response = hb::shared::net::cache_sync_response::deserialize(incoming))
			{
				m_context.content.apply(*response);
				enter_character_select();
				return;
			}
		}
		if (cache_state == server_request::status::failed)
		{
			enter_character_select(); // proceed with whatever the cache already holds on disk
		}
	}

	void login_screen::update_login(double step_seconds)
	{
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
			if (response->result == hb::shared::net::login_result::clock_skew)
			{
				const auto retry = m_request.retry_after_skew(response->server_window);
				if (retry == server_request::skew_retry::retried)
				{
					return; // resent once with the server's window; the wait overlay stays up
				}
				if (retry == server_request::skew_retry::connect_failed)
				{
					m_request.finish();
					m_overlay.show_message(lang::get("login.title"), lang::get("account.error_connect"));
					return;
				}
			}
			m_request.finish();
			if (response->result == hb::shared::net::login_result::ok)
			{
				m_context.session.account = m_account.get_value();
				m_context.session.password = m_password.get_value();
				m_context.session.characters = response->characters;
				begin_cache_sync();
			}
			else if (response->result == hb::shared::net::login_result::build_mismatch ||
			         response->result == hb::shared::net::login_result::clock_skew)
			{
				m_overlay.show_message(lang::get("login.title"), lang::get("login.error_build_mismatch"));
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
			m_overlay.show_busy(lang::get("login.title"), lang::get("login.waiting"), [this]() { cancel_login(); });
		}
	}

	void login_screen::build_effects(int out_w, int out_h)
	{
		if (out_w <= 0 || out_h <= 0)
		{
			return;
		}
		m_dust = std::make_unique<particle_system>(m_context.target, main_menu_screen::backdrop_dust(out_w, out_h));
		m_fx_out_w = out_w;
		m_fx_out_h = out_h;
	}

	void login_screen::render(renderer& target)
	{
		target.clear(background_color);
		sprite& backdrop = m_context.ui_screens[ui_screens::login];
		backdrop.draw_screen_cover(target, 0);

		// the lanterns + dust fill the WHOLE window; each glow maps through the cover fit to track its lantern
		int out_w = 0;
		int out_h = 0;
		target.get_output_size(out_w, out_h);
		if (out_w != m_fx_out_w || out_h != m_fx_out_h)
		{
			build_effects(out_w, out_h);
		}
		const hb::shared::sprite_sheet::sprite_frame bg = backdrop.get_frame(0);
		const cover_fit fit = compute_cover_fit(bg.width, bg.height, out_w, out_h);

		target.begin_overlay();
		if (const backdrop_flames::backdrop* flames = m_context.backdrops.find(ui_screens::login))
		{
			draw_backdrop_flames(target, m_glow.get(), m_glow_size, flames->flames, fit, flames->style, m_elapsed);
		}
		if (m_dust)
		{
			m_dust->render(target);
		}
		target.end_overlay();

		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		// the plate stretches to the title it carries (content_box.h), so a long one is never clipped
		const title_plate plate =
			content_box_title_plate(box, m_context.font_title, lang::get("login.title"), panel_area.width);
		draw_content_box(target, box, panel_area,
		                 content_box_style{.thick_frame = true, .header = 2, .show_label = true,
		                                   .label_min_width = plate.plate_w, .label_extra_height = plate.extra_h,
		                                   .bottom_ornament = true});
		draw_content_box_title(target, box, panel_area, m_context.font_title, plate);

		font& regular = m_context.font_general;
		regular.draw_text_shadowed(target, lang::get("login.account"), field_x, account_label_y, label_color,
		                           label_shadow_color);
		regular.draw_text_shadowed(target, lang::get("login.password"), field_x, password_label_y, label_color,
		                           label_shadow_color);
		m_boxes.render(target);

		// the remember-username checkbox (the kit checkbox), brightened under the cursor, and the label to the right
		const rect cb = checkbox_rect();
		const int box_y = cb.y + (cb.height - checkbox_size) / 2;
		draw_checkbox(target, checkbox_font(m_context.fonts), cb.x, box_y, m_remember,
		              cb.contains(m_context.mouse_x, m_context.mouse_y) ? checkbox_look::hover : checkbox_look::normal);
		regular.draw_text_shadowed(target, lang::get("login.remember_username"), cb.x + checkbox_size + checkbox_label_gap,
		                           cb.y + (cb.height - regular.get_line_height()) / 2, label_color, label_shadow_color);

		sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
		m_login.render(target, buttons, m_context.font_general_label, lang::get("login.button_login"));
		m_return.render(target, buttons, m_context.font_general_label, lang::get("login.button_return"));

		m_overlay.render(target);
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<agent_widget> login_screen::agent_widgets()
	{
		// the rects handle_event tests and the strings render draws, so the report cannot disagree with the
		// screen; under the modal overlay they are reported DISABLED, not omitted ("there but dead" != "gone")
		const bool live = !m_overlay.is_active();
		std::vector<agent_widget> out;
		add_widget_value(out, "login.account", widget_kind::text_field, lang::get("login.account"),
		                 m_account.bounds(), field_value(m_account.get_value(), m_account.is_masked()), live);
		add_widget_value(out, "login.password", widget_kind::text_field, lang::get("login.password"),
		                 m_password.bounds(), field_value(m_password.get_value(), m_password.is_masked()), live);
		add_widget_value(out, "login.remember", widget_kind::checkbox, lang::get("login.remember_username"),
		                 checkbox_rect(), std::string(checkbox_value(m_remember)), live);
		add_widget(out, "login.login", widget_kind::button, lang::get("login.button_login"),
		           m_login.bounds(), live);
		add_widget(out, "login.return", widget_kind::button, lang::get("login.button_return"),
		           m_return.bounds(), live);
		set_widget_owner(out, 0, "screen:login");
		m_overlay.agent_widgets(out);
		return out;
	}
#endif

} // namespace hb::client
