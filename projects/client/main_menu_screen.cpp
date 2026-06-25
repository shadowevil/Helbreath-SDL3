#include "main_menu_screen.h"

#include "account_create_screen.h"
#include "asset_ids.h"
#include "content_box.h"
#include "cover_fit.h"
#include "exit_screen.h"
#include "lang.h"
#include "login_screen.h"
#include "screen_manager.h"
#include "settings_screen.h"

#include "shared/game/pak.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string_view>
#include <vector>

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};
constexpr int view_width = 640;
constexpr int view_height = 480;
constexpr std::uint8_t darkening_opacity = 255; // the bottom darkening overlay opacity
constexpr float ground_fog_fraction = 0.18f; // the bottom ~18% of the window the fog fills (wider scene -> a bit more)

// the buttons in a row along the bottom, where the loading bar sits: the kit L button in each of its
// states, centered as a group, a fixed margin off the bottom (matching the loading bar)
constexpr std::size_t button_count = 4;
constexpr int button_gap = 16;
constexpr int button_bottom_margin = 25;
constexpr std::size_t button_login = 0;
constexpr std::size_t button_new_account = 1;
constexpr std::size_t button_settings = 2;
constexpr std::size_t button_exit = 3;
constexpr std::array<std::string_view, button_count> button_labels{"menu.login", "menu.new_account",
                                                                   "menu.settings", "menu.exit"};

// the two wall lanterns, located in the 16:9 gate image (1920x1080) in SOURCE-IMAGE pixels; the glow is
// centered on each flame and follows the image through the cover fit, so it stays on the lantern as the
// visible crop changes with resolution. (Estimated from the art; tweak if a glow sits off the flame.)
struct torch
{
	int image_x = 0; // glow center, in source-image pixels (1920x1080)
	int image_y = 0;
	double phase = 0.0; // a different phase per torch so they flicker independently
};
constexpr std::array<torch, 2> torches{{
	{674, 450, 0.0},
	{1246, 450, 2.5},
}};

// the radial glow: a warm white-yellow, additive, its brightness and size flickering like a flame
constexpr int glow_texture_size = 128;
constexpr color flame_color{255, 240, 180, 255}; // white-yellow
constexpr double glow_min_intensity = 0.5;
constexpr double glow_max_intensity = 1.0;
constexpr double glow_image_radius = 200.0; // glow radius in source-image pixels; scaled to the output by the cover fit
constexpr double glow_radius_jitter = 0.12; // +/- fraction of the radius, driven by the flicker

// a flame flicker in [0,1]: layered sines at incommensurate rates read as organic, never periodic
[[nodiscard]] double flicker(double t, double phase)
{
	const double v = 0.62 + 0.22 * std::sin(t * 10.0 + phase) + 0.12 * std::sin(t * 17.3 + phase * 2.3)
	                 + 0.08 * std::sin(t * 27.9 + phase * 0.6);
	return std::clamp(v, 0.0, 1.0);
}

// builds the radial glow sprite once: white RGB with a soft cubic alpha falloff from the center, so
// the draw tint colors it and the additive blend adds a concentrated, soft-edged light
[[nodiscard]] std::unique_ptr<texture> make_glow(renderer& target, int size)
{
	std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
	const double center = (size - 1) / 2.0;
	for (int y = 0; y < size; ++y)
	{
		for (int x = 0; x < size; ++x)
		{
			const double dx = x - center;
			const double dy = y - center;
			const double d = std::sqrt(dx * dx + dy * dy) / center; // 0 at center, 1 at the edge
			double a = d < 1.0 ? 1.0 - d : 0.0;
			a = a * a * a; // cubic falloff
			const std::size_t i =
				(static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4;
			pixels[i + 0] = 255;
			pixels[i + 1] = 255;
			pixels[i + 2] = 255;
			pixels[i + 3] = static_cast<std::uint8_t>(a * 255.0 + 0.5);
		}
	}
	return target.create_texture(pixels.data(), size, size);
}

} // namespace

main_menu_screen::main_menu_screen(screen_context& context)
	: screen(context)
{
	m_glow = make_glow(m_context.target, glow_texture_size);
	m_glow_size = glow_texture_size;

	int out_w = 0, out_h = 0;
	m_context.target.get_output_size(out_w, out_h);
	build_effects(out_w, out_h);
}

void main_menu_screen::build_effects(int out_w, int out_h)
{
	// the dust and fog live in the full window (output pixels) so they fill the whole widescreen scene,
	// and their pixel sizes / counts scale with the window so the density and feature size read the same
	// at any resolution (a 4:3 window matches the original look; wider windows simply show more of it).
	if (out_w <= 0 || out_h <= 0)
	{
		return;
	}
	const float scale = static_cast<float>(out_h) / static_cast<float>(view_height); // the UI's vertical scale
	const float area_ratio = static_cast<float>(out_w) * static_cast<float>(out_h)
	                         / (static_cast<float>(view_width) * static_cast<float>(view_height));

	// ambient dust: drifts right-to-left with a gentle swirl, kept faint so it is atmospheric only
	particle_config dust;
	dust.bounds = rect{0, 0, out_w, out_h};
	dust.count = static_cast<int>(46.0f * area_ratio + 0.5f); // keep the density as the area grows
	dust.drift_x = -40.0f * scale;
	dust.swirl_amplitude = 13.0f * scale;
	dust.swirl_frequency = 0.014f / scale;
	dust.size_min = 1.1f * scale;
	dust.size_max = 3.0f * scale;
	dust.edge_fade = 70.0f * scale;
	dust.trail_spacing = 2.5f * scale;
	m_dust = std::make_unique<particle_system>(m_context.target, dust);

	// thick scrolling ground fog: tileable noise layers drifting right-to-left along the bottom of the
	// scene, coarse/large near the ground and finer/smaller toward the back (depth). The band spans the
	// full width and the bottom ~18% of the window; the feature size scales with the window.
	const int band_h = static_cast<int>(static_cast<float>(out_h) * ground_fog_fraction + 0.5f);
	fog_config fog;
	fog.band = rect{0, out_h - band_h, out_w, band_h};
	fog.tile_width = static_cast<int>(320.0f * scale + 0.5f);
	fog.layers = 3;
	fog.base_cells = 8;
	fog.octaves = 3;
	fog.base_scroll = -20.0f * scale; // right-to-left
	fog.density = 0.62f;
	fog.contrast = 1.9f;
	fog.layer_alpha = 0.34f;
	fog.top_fade = 0.22f;
	fog.depth_size_near = 1.25f; // +25% feature size at the bottom (nearer)
	fog.depth_size_far = 0.5f;   // -50% feature size at the top (farther)
	fog.tint = color{162, 162, 170, 255};
	fog.seed = 0x666f67ull; // "fog"
	m_fog = std::make_unique<fog_field>(m_context.target, fog);

	m_fx_out_w = out_w;
	m_fx_out_h = out_h;
}

rect main_menu_screen::button_rect(std::size_t index)
{
	const hb::shared::pak::sprite_frame f =
		m_context.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_l_normal);
	const int fw = f.logical_width();
	const int fh = f.logical_height();
	const int total = static_cast<int>(button_count) * fw + (static_cast<int>(button_count) - 1) * button_gap;
	const int start_x = (view_width - total) / 2;
	const int x = start_x + static_cast<int>(index) * (fw + button_gap);
	const int y = view_height - button_bottom_margin - fh;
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
	return -1;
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
			// activate only if released over the same button it was pressed on; reset state before
			// activating, since activate() swaps the screen and may destroy this object
			const int released = m_pressed;
			m_pressed = -1;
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
	switch (button)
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

	// backdrop: the gate background (shared with the loading screen)
	sprite& backdrop = m_context.ui_screens[ui_screens::menu_backdrop];
	// 16:9 backdrop, cover-fit to fill the whole window (full image at 16:9, central 4:3 region at 4:3)
	backdrop.draw_screen_cover(target, ui_screens::menu_backdrop_background);

	// the scene effects (lights, dust, darkening, fog) fill the WHOLE window, matching the cover-fit
	// backdrop. Rebuild the dust + fog if the window changed, then derive the image->output mapping that
	// places the lantern glows where their lanterns ended up in the visible crop.
	int out_w = 0, out_h = 0;
	target.get_output_size(out_w, out_h);
	if (out_w != m_fx_out_w || out_h != m_fx_out_h)
	{
		build_effects(out_w, out_h);
	}
	const hb::shared::pak::sprite_frame bg = backdrop.get_frame(ui_screens::menu_backdrop_background);
	const cover_fit fit = compute_cover_fit(bg.width, bg.height, out_w, out_h);

	// everything below draws in output space so it follows the widescreen scene rather than being pinned
	// to the centered 4:3 region; the buttons return to the 4:3 view after end_overlay
	target.begin_overlay();

	// flickering torch glows over the wall lanterns: white-yellow, additive, each on its own flicker so
	// the page reads as lit by live flame. Each glow is mapped from its source-image position through the
	// cover fit, so it tracks its lantern as the visible crop changes with resolution.
	if (m_glow)
	{
		for (const torch& flame : torches)
		{
			const double f = flicker(m_elapsed, flame.phase);
			const double intensity = glow_min_intensity + (glow_max_intensity - glow_min_intensity) * f;
			const double radius =
				glow_image_radius * fit.scale() * (1.0 - glow_radius_jitter + 2.0 * glow_radius_jitter * f);
			const float center_x = fit.to_output_x(static_cast<float>(flame.image_x));
			const float center_y = fit.to_output_y(static_cast<float>(flame.image_y));
			const color tint{flame_color.r, flame_color.g, flame_color.b,
			                 static_cast<std::uint8_t>(intensity * 255.0 + 0.5)};
			target.draw_tinted_scaled_additive(
				*m_glow, rect{0, 0, m_glow_size, m_glow_size}, static_cast<float>(center_x - radius),
				static_cast<float>(center_y - radius), static_cast<float>(2.0 * radius),
				static_cast<float>(2.0 * radius), tint);
		}
	}

	// ambient dust drifting across the whole scene, behind the bottom UI
	if (m_dust)
	{
		m_dust->render(target);
	}

	// the bottom darkening, stretched across the FULL window width and dropped down by half its height
	// (only its top half shows; the rest runs off the screen bottom) so it sits low behind the buttons
	const hb::shared::pak::sprite_frame dark = backdrop.get_frame(ui_screens::menu_backdrop_darkening);
	const int dark_h = static_cast<int>(static_cast<float>(dark.logical_height())
	                                        * (static_cast<float>(out_h) / static_cast<float>(view_height))
	                                    + 0.5f);
	backdrop.draw_tinted_scaled(target, ui_screens::menu_backdrop_darkening,
	                            rect{0, out_h - dark_h / 2, out_w, dark_h},
	                            color{255, 255, 255, darkening_opacity});

	// thick ground fog over the lower scene (drawn after the darkening so the dense fog reads fully)
	if (m_fog)
	{
		m_fog->render(target);
	}

	target.end_overlay();

	// the three buttons along the bottom, each in its state (normal / hover / pressed), label centered
	sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
	for (std::size_t i = 0; i < button_count; ++i)
	{
		draw_kit_button(target, buttons, m_context.font_label, button_rect(i), lang::get(button_labels[i]),
		                ui_widgets::kit_btn_l_normal, i == m_focus, static_cast<int>(i) == m_pressed);
	}
}

} // namespace hb::client
