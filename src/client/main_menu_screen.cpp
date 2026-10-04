#include "main_menu_screen.h"

#include "account_create_screen.h"
#include "asset_ids.h"
#include "content_box.h"
#include "cover_fit.h"
#include "exit_screen.h"
#include "font_cache.h"
#include "lang.h"
#include "login_screen.h"
#include "screen_manager.h"
#include "settings_screen.h"

#include "shared/game/sprite_sheet.h"
#include "shared/util/log.h"
#include "shared/util/version.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	main_menu_screen::main_menu_screen(screen_context& context)
		: screen(context)
	{
		m_glow = make_glow(m_context.target, glow_texture_size);
		m_glow_size = glow_texture_size;

		int out_w = 0;
		int out_h = 0;
		m_context.target.get_output_size(out_w, out_h);
		build_effects(out_w, out_h);

		// the shared ambiance BED, owned by the sound manager: it plays on through login and character select
		// and never restarts when the menu is re-entered on the same track
		m_context.audio.play_ambiance_bed(ambiance_bed);
	}

	particle_config main_menu_screen::backdrop_dust(int out_w, int out_h)
	{
		// sized in output pixels and scaled with the window, so the density and mote size read the same at any
		// resolution (a 4:3 window matches the original look; a wider one shows more of it)
		const float scale = static_cast<float>(out_h) / static_cast<float>(native_height);
		const float area_ratio = static_cast<float>(out_w) * static_cast<float>(out_h)
		                         / (static_cast<float>(native_width) * static_cast<float>(native_height));
		particle_config dust;
		dust.bounds = rect{0, 0, out_w, out_h};
		dust.count = static_cast<int>(dust_count_at_view * area_ratio + round_to_nearest);
		dust.drift_x = dust_drift_x * scale;
		dust.swirl_amplitude = dust_swirl_amplitude * scale;
		dust.swirl_frequency = dust_swirl_frequency / scale;
		dust.size_min = dust_size_min * scale;
		dust.size_max = dust_size_max * scale;
		dust.edge_fade = dust_edge_fade * scale;
		dust.trail_spacing = dust_trail_spacing * scale;
		return dust;
	}

	void main_menu_screen::build_effects(int out_w, int out_h)
	{
		if (out_w <= 0 || out_h <= 0)
		{
			return;
		}
		const float scale = static_cast<float>(out_h) / static_cast<float>(native_height); // the UI's vertical scale
		m_dust = std::make_unique<particle_system>(m_context.target, backdrop_dust(out_w, out_h));

		const int band_h = static_cast<int>(static_cast<float>(out_h) * ground_fog_fraction + round_to_nearest);
		fog_config fog;
		fog.band = rect{0, out_h - band_h, out_w, band_h};
		fog.tile_width = static_cast<int>(fog_tile_width_at_view * scale + round_to_nearest);
		fog.layers = fog_layers;
		fog.base_cells = fog_base_cells;
		fog.octaves = fog_octaves;
		fog.base_scroll = fog_scroll_at_view * scale;
		fog.density = fog_density;
		fog.contrast = fog_contrast;
		fog.layer_alpha = fog_layer_alpha;
		fog.top_fade = fog_top_fade;
		fog.depth_size_near = fog_size_near;
		fog.depth_size_far = fog_size_far;
		fog.tint = fog_tint;
		fog.seed = fog_seed;
		m_fog = std::make_unique<fog_field>(m_context.target, fog);

		m_fx_out_w = out_w;
		m_fx_out_h = out_h;
	}

	rect main_menu_screen::button_rect(std::size_t index)
	{
		const hb::shared::sprite_sheet::sprite_frame f =
			m_context.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_l_normal);
		const int fw = f.logical_width();
		const int fh = f.logical_height();
		const int total = static_cast<int>(button_count) * fw + (static_cast<int>(button_count) - 1) * button_gap;
		const int start_x = (native_width - total) / 2;
		const int x = start_x + static_cast<int>(index) * (fw + button_gap);
		const int y = native_height - button_bottom_margin - fh;
		return rect{x, y, fw, fh};
	}

	int main_menu_screen::button_at(int x, int y)
	{
		for (std::size_t i = 0; i < button_count; ++i)
		{
			if (button_rect(i).contains(x, y))
			{
				return static_cast<int>(i);
			}
		}
		return no_button;
	}

	void main_menu_screen::handle_event(const event& incoming)
	{
		switch (incoming.type)
		{
		case event_type::mouse_move:
		{
			const int hovered = button_at(incoming.x, incoming.y);
			if (hovered >= 0)
			{
				m_focus = static_cast<std::size_t>(hovered); // sticky: leaving keeps the last focus
			}
			break;
		}
		case event_type::mouse_button_down:
			if (incoming.button == mouse_button::left)
			{
				const int pressed = button_at(incoming.x, incoming.y);
				if (pressed >= 0)
				{
					m_focus = static_cast<std::size_t>(pressed);
					m_pressed = pressed;
				}
			}
			break;
		case event_type::mouse_button_up:
			if (incoming.button == mouse_button::left && m_pressed >= 0)
			{
				// released over the button it was pressed on; reset first, since activate() may destroy this screen
				const int released = m_pressed;
				m_pressed = no_button;
				if (button_at(incoming.x, incoming.y) == released)
				{
					activate(static_cast<std::size_t>(released));
				}
			}
			break;
		case event_type::key_down:
			if (incoming.key == key_code::up)
			{
				m_focus = (m_focus == 0) ? button_count - 1 : m_focus - 1;
			}
			else if (incoming.key == key_code::down)
			{
				m_focus = (m_focus + 1) % button_count;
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

	void main_menu_screen::activate(std::size_t button)
	{
		// every activation plays the conventional ui_click (a no-op until that asset is declared)
		m_context.audio.play_ui_click();
		switch (static_cast<menu_button>(button))
		{
		case button_login:
			// the original's server-selection step is cut (scope decision) - straight in
			m_context.manager.set_screen<login_screen>();
			break;
		case button_new_account:
			m_context.manager.set_screen<account_create_screen>();
			break;
		case button_settings:
			m_context.manager.set_screen<settings_screen>();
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
		m_elapsed += step_seconds;
		if (m_dust)
		{
			m_dust->update(step_seconds);
		}
		if (m_fog)
		{
			m_fog->update(step_seconds);
		}
	}

	void main_menu_screen::render(renderer& target)
	{
		target.clear(background_color);

		sprite& backdrop = m_context.ui_screens[ui_screens::menu_backdrop];
		backdrop.draw_screen_cover(target, ui_screens::menu_backdrop_background);

		// the scene effects fill the WHOLE window like the cover-fit backdrop; the lantern glows map through
		// the cover fit so they stay on their lanterns as the visible crop changes
		int out_w = 0;
		int out_h = 0;
		target.get_output_size(out_w, out_h);
		if (out_w != m_fx_out_w || out_h != m_fx_out_h)
		{
			build_effects(out_w, out_h);
		}
		const hb::shared::sprite_sheet::sprite_frame bg = backdrop.get_frame(ui_screens::menu_backdrop_background);
		const cover_fit fit = compute_cover_fit(bg.width, bg.height, out_w, out_h);

		// output space, so the effects follow the widescreen scene; the buttons return to the 4:3 view after
		target.begin_overlay();

		draw_backdrop_flames(target, m_glow.get(), m_glow_size, torches, fit, torch_style, m_elapsed);

		if (m_dust)
		{
			m_dust->render(target);
		}

		// the bottom darkening across the full window, dropped by half its height so it sits low behind the buttons
		const hb::shared::sprite_sheet::sprite_frame dark = backdrop.get_frame(ui_screens::menu_backdrop_darkening);
		const int dark_h = static_cast<int>(static_cast<float>(dark.logical_height())
		                                        * (static_cast<float>(out_h) / static_cast<float>(native_height))
		                                    + round_to_nearest);
		backdrop.draw_tinted_scaled(target, ui_screens::menu_backdrop_darkening,
		                            rect{0, out_h - dark_h / 2, out_w, dark_h},
		                            color{255, 255, 255, darkening_opacity});

		// the fog after the darkening, so the dense fog reads fully
		if (m_fog)
		{
			m_fog->render(target);
		}

		target.end_overlay();

		sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
		for (std::size_t i = 0; i < button_count; ++i)
		{
			draw_kit_button(target, buttons, m_context.font_general_label, button_rect(i), lang::get(button_labels[i]),
			                ui_widgets::kit_btn_l_normal, i == m_focus, static_cast<int>(i) == m_pressed);
		}

		// the version stamp in the WINDOW's bottom-left corner: output space measures real pixels, so the run
		// draws at logical_scale(); formatted once
		static const std::string version_line = std::format("client {}", hb::shared::version_string(hb::shared::component::client));
		const float pixel_scale = target.logical_scale();
		// the 1999 client drew its version in the gauge digits: the same face here, at the body text's size
		font& version_font = m_context.fonts.at(font_face::digits, m_context.font_regular.get_pixel_height());
		const float footer_x = static_cast<float>(version_margin) * pixel_scale;
		const float footer_y =
			static_cast<float>(out_h)
			- static_cast<float>(version_margin + version_font.get_line_height()) * pixel_scale;

		target.begin_overlay();
		for (const auto& [shadow_dx, shadow_dy] : version_shadow_offsets)
		{
			version_font.draw_text_scaled(target, version_line,
			                              footer_x + static_cast<float>(shadow_dx) * pixel_scale,
			                              footer_y + static_cast<float>(shadow_dy) * pixel_scale, pixel_scale,
			                              version_shadow);
		}
		version_font.draw_text_scaled(target, version_line, footer_x, footer_y, pixel_scale, version_color);
		target.end_overlay();
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<agent_widget> main_menu_screen::agent_widgets()
	{
		// the same button_rect the hover, the draw and button_at all run through
		std::vector<agent_widget> out;
		const std::array<std::string_view, button_count> ids{"main_menu.login", "main_menu.new_account",
		                                                     "main_menu.settings", "main_menu.exit"};
		for (std::size_t i = 0; i < button_count; ++i)
		{
			add_widget(out, std::string(ids[i]), widget_kind::button, lang::get(button_labels[i]),
			           button_rect(i));
		}
		set_widget_owner(out, 0, "screen:main_menu");
		return out;
	}
#endif

} // namespace hb::client
