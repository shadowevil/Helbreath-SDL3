#include "login_screen.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "character_select_screen.h"
#include "content_box.h"
#include "content_cache.h"
#include "cover_fit.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "screen_manager.h"
#include "ui_colors.h"
#include "ui_effects.h"

#include "shared/game/sprite_sheet.h"
#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};
constexpr int view_width = 640;
constexpr int view_height = 480;

// the content-box panel: reduced 25% from 300x250, dropped to the lower-centre. All the interior
// positions below are relative to it, so moving/resizing the panel moves its contents with it.
constexpr rect panel_area{207, 193, 225, 188};

// account / password fields and their labels inside the panel
constexpr int field_x = panel_area.x + 24;
constexpr int field_width = panel_area.width - 48;
constexpr int field_height = 18;
constexpr int account_label_y = panel_area.y + 16;
constexpr int account_field_y = panel_area.y + 32;
constexpr int password_label_y = panel_area.y + 58;
constexpr int password_field_y = panel_area.y + 74;

// remember-username checkbox (box drawn at this corner; label to its right)
constexpr int checkbox_x = panel_area.x + 24;
constexpr int checkbox_y = panel_area.y + 100;

// Login / Return as kit L buttons, a centered row near the bottom of the panel
constexpr int button_gap = 16;
constexpr int button_y = panel_area.y + 141;
constexpr color label_color = ui_colors::gold_label;
constexpr color label_shadow_color = ui_colors::text_shadow;

// the two wall lanterns in the 16:9 login image (1920x1080), in SOURCE-IMAGE pixels; the glow is centered
// on each and follows the image through the cover fit, 25% less intense than the menu's torches.
// (Estimated from the art; tweak if a glow sits off the flame.)
struct lantern
{
	int image_x = 0; // glow center, in source-image pixels (1920x1080)
	int image_y = 0;
	double phase = 0.0;
};
constexpr std::array<lantern, 2> lanterns{{
	{580, 250, 0.0},
	{1340, 250, 2.5},
}};

constexpr int glow_texture_size = 128;
constexpr color flame_color{255, 240, 180, 255}; // white-yellow
constexpr double glow_min_intensity = 0.375;     // the menu's 0.5 x 0.75
constexpr double glow_max_intensity = 0.75;      // the menu's 1.0 x 0.75
constexpr double glow_image_radius = 200.0; // glow radius in source-image pixels; scaled to the output by the cover fit
constexpr double glow_radius_jitter = 0.12;

// the remembered-username store lives in the client's base directory (the asset root)
[[nodiscard]] std::filesystem::path remembered_file(const std::filesystem::path& root)
{
	return root / "remembered_account.txt";
}

[[nodiscard]] std::string read_remembered(const std::filesystem::path& root)
{
	std::ifstream in(remembered_file(root));
	std::string name;
	if (in)
	{
		std::getline(in, name);
	}
	return name;
}

void write_remembered(const std::filesystem::path& root, const std::string& name)
{
	std::ofstream out(remembered_file(root), std::ios::trunc);
	if (out)
	{
		out << name;
	}
}

void delete_remembered(const std::filesystem::path& root)
{
	std::error_code ec;
	std::filesystem::remove(remembered_file(root), ec);
}

} // namespace

login_screen::login_screen(screen_context& context)
	: screen(context),
	  m_account(rect{field_x, account_field_y, field_width, field_height}, context.font_regular, false,
	            hb::shared::net::account_name_size),
	  m_password(rect{field_x, password_field_y, field_width, field_height}, context.font_regular, true,
	             hb::shared::net::account_password_size),
	  m_overlay(context.font_regular, context.font_title, context.ui_widgets[ui_widgets::content_box])
{
	m_boxes.add(m_account);
	m_boxes.add(m_password);
	m_boxes.activate(0);

	m_glow = make_glow(m_context.target, glow_texture_size);
	m_glow_size = glow_texture_size;

	int out_w = 0, out_h = 0;
	m_context.target.get_output_size(out_w, out_h);
	build_effects(out_w, out_h);

	// prefill from the remembered username if one is stored; with the account already filled, start the
	// focus on the password field so the player can type straight into it
	m_remembered_name = read_remembered(m_context.asset_root);
	if (!m_remembered_name.empty())
	{
		m_account.set_value(m_remembered_name);
		m_remember = true;
		m_boxes.activate(1);
	}
}

rect login_screen::button_rect(int index)
{
	const hb::shared::sprite_sheet::sprite_frame f =
		m_context.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_l_normal);
	const int fw = f.logical_width();
	const int total = 2 * fw + button_gap;
	const int start_x = panel_area.x + (panel_area.width - total) / 2;
	const int x = start_x + index * (fw + button_gap);
	return rect{x, button_y, fw, f.logical_height()};
}

rect login_screen::checkbox_rect()
{
	const hb::shared::sprite_sheet::sprite_frame box =
		m_context.ui_widgets[ui_widgets::checkbox].get_frame(ui_widgets::checkbox_box);
	return rect{checkbox_x, checkbox_y, box.logical_width(), box.logical_height()};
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
	if (m_overlay.handle_event(incoming))
	{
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

	if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
	{
		if (checkbox_rect().contains(incoming.x, incoming.y))
		{
			toggle_remember();
		}
		else if (button_rect(0).contains(incoming.x, incoming.y))
		{
			m_context.audio.play_ui_click();
			on_connect();
		}
		else if (button_rect(1).contains(incoming.x, incoming.y))
		{
			m_context.audio.play_ui_click();
			on_return();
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

	// the credential request: the server verifies and answers with the account's character list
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

void login_screen::begin_cache_sync()
{
	// second login-server request: offer the hashes we hold for archetype_presets + loc_archetype; the server
	// answers UNCHANGED or the fresh bytes. The loading overlay stays up; update() services m_cache_request.
	if (m_cache_request.begin(m_context.content
	                              .build_request(std::string(hb::shared::net::cache_default_locale),
	                                             cache_resources::char_select)
	                              .serialize()))
	{
		m_fetching_cache = true;
		return;
	}
	enter_character_select(); // could not open the cache request: proceed with the on-disk / built-in fallback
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

	// after a successful login: service the char-select cache handshake, then enter character select. A cache
	// answer, a failure, or a timeout all fall through to enter_character_select (the on-disk copy / built-in
	// fallback covers a miss), so login never stalls on the cache.
	if (m_fetching_cache)
	{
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
		return;
	}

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
			begin_cache_sync(); // fetch archetype_presets + loc_archetype, then enter character select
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

void login_screen::build_effects(int out_w, int out_h)
{
	if (out_w <= 0 || out_h <= 0)
	{
		return;
	}
	// the dust lives in the full window (output pixels); its size and count scale with the window so the
	// density and mote size read the same at any resolution (a 4:3 window matches the original look)
	const float scale = static_cast<float>(out_h) / static_cast<float>(view_height);
	const float area_ratio = static_cast<float>(out_w) * static_cast<float>(out_h)
	                         / (static_cast<float>(view_width) * static_cast<float>(view_height));
	particle_config dust;
	dust.bounds = rect{0, 0, out_w, out_h};
	dust.count = static_cast<int>(46.0f * area_ratio + 0.5f);
	dust.drift_x = -40.0f * scale;
	dust.swirl_amplitude = 13.0f * scale;
	dust.swirl_frequency = 0.014f / scale;
	dust.size_min = 1.1f * scale;
	dust.size_max = 3.0f * scale;
	dust.edge_fade = 70.0f * scale;
	dust.trail_spacing = 2.5f * scale;
	m_dust = std::make_unique<particle_system>(m_context.target, dust);
	m_fx_out_w = out_w;
	m_fx_out_h = out_h;
}

void login_screen::render(renderer& target)
{
	target.clear(background_color);
	// 16:9 backdrop, cover-fit to fill the whole window (full image at 16:9, central 4:3 region at 4:3)
	sprite& backdrop = m_context.ui_screens[ui_screens::login];
	backdrop.draw_screen_cover(target, 0);

	// the lanterns + dust fill the WHOLE window, matching the cover-fit backdrop. Rebuild the dust if the
	// window changed, then map each lantern from its source-image position through the cover fit so its
	// glow tracks the lantern as the visible crop changes.
	int out_w = 0, out_h = 0;
	target.get_output_size(out_w, out_h);
	if (out_w != m_fx_out_w || out_h != m_fx_out_h)
	{
		build_effects(out_w, out_h);
	}
	const hb::shared::sprite_sheet::sprite_frame bg = backdrop.get_frame(0);
	const cover_fit fit = compute_cover_fit(bg.width, bg.height, out_w, out_h);

	target.begin_overlay();

	// the two lanterns, lit with a flickering white-yellow glow (25% dimmer than the menu's torches),
	// each mapped from its source-image position through the cover fit
	if (m_glow)
	{
		for (const lantern& light : lanterns)
		{
			const double f = flicker(m_elapsed, light.phase);
			const double intensity = glow_min_intensity + (glow_max_intensity - glow_min_intensity) * f;
			const double radius =
				glow_image_radius * fit.scale() * (1.0 - glow_radius_jitter + 2.0 * glow_radius_jitter * f);
			const float center_x = fit.to_output_x(static_cast<float>(light.image_x));
			const float center_y = fit.to_output_y(static_cast<float>(light.image_y));
			const color tint{flame_color.r, flame_color.g, flame_color.b,
			                 static_cast<std::uint8_t>(intensity * 255.0 + 0.5)};
			target.draw_tinted_scaled_additive(
				*m_glow, rect{0, 0, m_glow_size, m_glow_size}, static_cast<float>(center_x - radius),
				static_cast<float>(center_y - radius), static_cast<float>(2.0 * radius),
				static_cast<float>(2.0 * radius), tint);
		}
	}

	// ambient dust drifting across the whole scene, behind the panel
	if (m_dust)
	{
		m_dust->render(target);
	}

	target.end_overlay();

	// the content-box panel (thick frame + header 2 + label), centered
	sprite& box = m_context.ui_widgets[ui_widgets::content_box];
	draw_content_box(target, box, panel_area,
	                 content_box_style{.thick_frame = true, .header = 2, .show_label = true,
	                                   .bottom_ornament = true});

	// the title on the header's label plate
	draw_content_box_title(target, box, panel_area, m_context.font_title, lang::get("login.title"));

	// field labels + boxes
	font& regular = m_context.font_regular;
	regular.draw_text_shadowed(target, lang::get("login.account"), field_x, account_label_y, label_color,
	                           label_shadow_color);
	regular.draw_text_shadowed(target, lang::get("login.password"), field_x, password_label_y, label_color,
	                           label_shadow_color);
	m_boxes.render(target);

	// remember-username checkbox: the box, the check over it when set, and the label to the right
	sprite& checkbox = m_context.ui_widgets[ui_widgets::checkbox];
	const rect cb = checkbox_rect();
	checkbox.draw(target, ui_widgets::checkbox_box, cb.x, cb.y);
	if (m_remember)
	{
		const hb::shared::sprite_sheet::sprite_frame chk = checkbox.get_frame(ui_widgets::checkbox_check);
		checkbox.draw(target, ui_widgets::checkbox_check, cb.x + (cb.width - chk.logical_width()) / 2,
		              cb.y + (cb.height - chk.logical_height()) / 2);
	}
	regular.draw_text_shadowed(target, lang::get("login.remember_username"), cb.x + cb.width + 8,
	                           cb.y + (cb.height - regular.get_line_height()) / 2, label_color, label_shadow_color);

	// Login / Return as kit L buttons, hover-lit with a centered label
	sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
	const std::string_view button_labels[2] = {lang::get("login.button_login"), lang::get("login.button_return")};
	for (int i = 0; i < 2; ++i)
	{
		const rect r = button_rect(i);
		draw_kit_button(target, buttons, m_context.font_label, r, button_labels[i],
		                ui_widgets::kit_btn_l_normal, r.contains(m_context.mouse_x, m_context.mouse_y), false);
	}

	m_overlay.render(target);
}

#ifdef DEF_CLAUDE_TESTING
std::vector<agent_widget> login_screen::agent_widgets()
{
	// The same rects handle_event tests against (button_rect / checkbox_rect / the text boxes' own
	// bounds) and the same lang.json strings render draws - so this report cannot disagree with the
	// screen, which is the whole reason it is built here rather than transcribed into the playbook.
	//
	// The connection overlay is modal - while it is up every one of these is drawn but dead, so they are
	// reported DISABLED rather than omitted: "the button is there and cannot be clicked" is a different
	// finding from "the button is gone".
	const bool live = !m_overlay.is_active();
	std::vector<agent_widget> out;
	add_widget_value(out, "login.account", widget_kind::text_field, lang::get("login.account"),
	                 m_account.bounds(), field_value(m_account.get_value(), m_account.is_masked()), live);
	add_widget_value(out, "login.password", widget_kind::text_field, lang::get("login.password"),
	                 m_password.bounds(), field_value(m_password.get_value(), m_password.is_masked()), live);
	add_widget_value(out, "login.remember", widget_kind::checkbox, lang::get("login.remember_username"),
	                 checkbox_rect(), std::string(checkbox_value(m_remember)), live);
	add_widget(out, "login.login", widget_kind::button, lang::get("login.button_login"), button_rect(0), live);
	add_widget(out, "login.return", widget_kind::button, lang::get("login.button_return"), button_rect(1),
	           live);
	set_widget_owner(out, 0, "screen:login");
	return out;
}
#endif

} // namespace hb::client
